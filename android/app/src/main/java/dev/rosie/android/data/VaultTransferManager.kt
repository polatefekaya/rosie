package dev.rosie.android.data

import android.content.Context
import android.net.Uri
import android.provider.OpenableColumns
import dev.rosie.android.net.RosieClient
import dev.rosie.android.net.VwpProtocol
import java.io.File
import java.io.FileOutputStream
import java.io.RandomAccessFile
import java.security.MessageDigest
import java.util.UUID
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.Executors

/**
 * Data-Lossless Client-Side Upload Outbox & On-Demand Download Engine for Rosie Drop-Vault.
 *
 * Guarantees:
 *  - Files live strictly on the Rosie server (zero permanent client-side file sync).
 *  - Every picked or shared Android `content://` URI is streamed once into an ephemeral local
 *    outbox file with SHA-256 verification and durable JSON manifest (`pending_uploads.json`).
 *  - Uploads run in 64 KB binary VWP chunks (`PUT_INIT -> PUT_CHUNK* -> PUT_COMMIT`) and resume
 *    automatically from the server's `bytes_received` offset after Wi-Fi drops or app restarts.
 *  - Local staged copy is deleted immediately upon server `PUT_COMMIT` ACK.
 */
class VaultTransferManager(
    context: Context,
    private val client: RosieClient,
    private val callbacks: Callbacks,
) {
    interface Callbacks {
        fun onPendingUploadsChanged(items: List<PendingUploadSnap>)
        fun onUploadCommitted(fileName: String, fileId: String, linkMeetingId: String)
        fun onUploadFailed(fileName: String, error: String)
        fun onDownloadComplete(file: File, mime: String, title: String)
        fun onDownloadFailed(title: String, error: String)
    }

    data class PendingUploadSnap(
        val uploadId: String,
        val fileName: String,
        val scope: String,
        val totalSize: Long,
        val bytesAcked: Long,
        val linkMeetingId: String,
        val state: String, // "QUEUED" | "UPLOADING" | "FAILED"
        val error: String = "",
    ) {
        val progress: Float
            get() = if (totalSize <= 0L) 0f else (bytesAcked.toFloat() / totalSize.toFloat()).coerceIn(0f, 1f)
    }

    private data class QueuedJob(
        val uploadId: String,
        val fileName: String,
        val mime: String,
        val scope: String,
        val totalSize: Long,
        val sha256: String,
        val linkKind: String,
        val linkId: String,
        val blobPath: String,
        @Volatile var bytesAcked: Long = 0L,
        @Volatile var state: String = "QUEUED",
        @Volatile var error: String = "",
    )

    private data class ActiveDownload(
        val fileId: String,
        val title: String,
        val mime: String,
        val outFile: File,
        val fos: FileOutputStream,
        var offset: Long = 0L,
        var totalSize: Long = 0L,
    )

    private val appContext = context.applicationContext
    private val stageDir = File(appContext.cacheDir, "rosie_pending_uploads").apply { mkdirs() }
    private val downloadDir = File(appContext.cacheDir, "rosie_downloads").apply { mkdirs() }
    private val manifestFile = File(stageDir, "pending_uploads.json")

    private val ioExecutor = Executors.newSingleThreadExecutor { r ->
        Thread(r, "rosie-vault-xfer").apply { isDaemon = true }
    }

    private val queue = CopyOnWriteArrayList<QueuedJob>()
    @Volatile private var activeUpload: QueuedJob? = null
    @Volatile private var activeUploadReqId: Int = 0
    @Volatile private var activeDownload: ActiveDownload? = null
    @Volatile private var activeDownloadReqId: Int = 0

    init {
        ioExecutor.execute {
            loadManifestLocked()
            emitSnapshots()
        }
    }

    fun pendingSnapshots(): List<PendingUploadSnap> = queue.map {
        PendingUploadSnap(
            uploadId = it.uploadId,
            fileName = it.fileName,
            scope = it.scope,
            totalSize = it.totalSize,
            bytesAcked = it.bytesAcked,
            linkMeetingId = if (it.linkKind == "meeting") it.linkId else "",
            state = it.state,
            error = it.error,
        )
    }

    /** Stage an Android `content://` URI into the durable outbox and pump immediately if online. */
    fun enqueueUri(
        uri: Uri,
        scope: String = "private",
        linkMeetingId: String = "",
    ) {
        ioExecutor.execute {
            val resolvedName = resolveDisplayName(uri)
            val resolvedMime = appContext.contentResolver.getType(uri) ?: guessMime(resolvedName)
            val safeName = sanitizeFilename(resolvedName)
            val uploadId = "up_" + UUID.randomUUID().toString().replace("-", "").take(16)
            val blobFile = File(stageDir, "$uploadId.blob")

            try {
                val md = MessageDigest.getInstance("SHA-256")
                var total = 0L
                val input = appContext.contentResolver.openInputStream(uri)
                    ?: throw IllegalStateException("Unable to read selected file")
                input.use { ins ->
                    FileOutputStream(blobFile).use { fos ->
                        val buf = ByteArray(65536)
                        while (true) {
                            val n = ins.read(buf)
                            if (n <= 0) break
                            md.update(buf, 0, n)
                            fos.write(buf, 0, n)
                            total += n.toLong()
                        }
                        fos.fd.sync()
                    }
                }
                if (total <= 0L) {
                    blobFile.delete()
                    callbacks.onUploadFailed(safeName, "File is empty")
                    return@execute
                }
                val shaHex = md.digest().joinToString("") { "%02x".format(it) }
                val job = QueuedJob(
                    uploadId = uploadId,
                    fileName = safeName,
                    mime = resolvedMime,
                    scope = if (scope.equals("shared", true)) "shared" else "private",
                    totalSize = total,
                    sha256 = shaHex,
                    linkKind = if (linkMeetingId.isNotBlank()) "meeting" else "",
                    linkId = linkMeetingId.trim(),
                    blobPath = blobFile.absolutePath,
                )
                queue.add(job)
                saveManifestLocked()
                emitSnapshots()
                pumpNextUploadLocked()
            } catch (t: Throwable) {
                blobFile.delete()
                callbacks.onUploadFailed(safeName, t.message ?: "Failed to stage file")
            }
        }
    }

    /** Retry any failed pending uploads and resume pumping when connected. */
    fun flushQueue() {
        ioExecutor.execute {
            for (job in queue) {
                if (job.state == "FAILED") {
                    job.state = "QUEUED"
                    job.error = ""
                }
            }
            if (activeUpload != null && !client.authenticated) {
                activeUpload?.state = "QUEUED"
                activeUpload = null
                activeUploadReqId = 0
            }
            emitSnapshots()
            pumpNextUploadLocked()
        }
    }

    fun onDisconnected() {
        ioExecutor.execute {
            activeUpload?.let { it.state = "QUEUED" }
            activeUpload = null
            activeUploadReqId = 0
            activeDownload?.let { dl ->
                runCatching { dl.fos.close() }
                dl.outFile.delete()
                callbacks.onDownloadFailed(dl.title, "Disconnected during download")
            }
            activeDownload = null
            activeDownloadReqId = 0
            emitSnapshots()
        }
    }

    fun cancelUpload(uploadId: String) {
        ioExecutor.execute {
            val job = queue.firstOrNull { it.uploadId == uploadId } ?: return@execute
            if (activeUpload?.uploadId == uploadId) {
                if (client.authenticated) {
                    client.sendVaultBlobReq(
                        op = VwpProtocol.VBLOB_PUT_ABORT,
                        metaJson = "{\"upload_id\":\"${jsonEsc(uploadId)}\"}",
                    )
                }
                activeUpload = null
                activeUploadReqId = 0
            }
            queue.remove(job)
            File(job.blobPath).delete()
            saveManifestLocked()
            emitSnapshots()
            pumpNextUploadLocked()
        }
    }

    /** Start an on-demand ephemeral download (`VBLOB_GET_CHUNK`) for opening/sharing original file. */
    fun downloadOriginal(fileId: String, title: String, relPath: String, mime: String) {
        ioExecutor.execute {
            if (!client.authenticated) {
                callbacks.onDownloadFailed(title, "Desktop server offline")
                return@execute
            }
            activeDownload?.let { prev ->
                runCatching { prev.fos.close() }
                prev.outFile.delete()
            }
            val safeName = sanitizeFilename(relPath.substringAfterLast('/').ifBlank { title.ifBlank { "$fileId.bin" } })
            val outFile = File(downloadDir, "${fileId.take(12)}_$safeName")
            runCatching { outFile.delete() }
            try {
                val fos = FileOutputStream(outFile)
                val dl = ActiveDownload(fileId, title, mime, outFile, fos)
                activeDownload = dl
                val meta = "{\"file_id\":\"${jsonEsc(fileId)}\"}"
                activeDownloadReqId = client.sendVaultBlobReq(
                    op = VwpProtocol.VBLOB_GET_CHUNK,
                    offset = 0L,
                    totalSize = CHUNK_SIZE.toLong(),
                    metaJson = meta,
                )
                if (activeDownloadReqId == 0) {
                    fos.close()
                    outFile.delete()
                    activeDownload = null
                    callbacks.onDownloadFailed(title, "Failed to start download")
                }
            } catch (t: Throwable) {
                callbacks.onDownloadFailed(title, t.message ?: "Download init error")
            }
        }
    }

    /** Called by `RosieSessionHub` whenever a `MSG_VAULT_BLOB_RESP` frame arrives. */
    fun handleBlobResp(msg: VwpProtocol.VaultBlobRespMsg) {
        ioExecutor.execute {
            if (msg.op == VwpProtocol.VBLOB_GET_CHUNK) {
                handleDownloadRespLocked(msg)
            } else {
                handleUploadRespLocked(msg)
            }
        }
    }

    private fun pumpNextUploadLocked() {
        if (!client.authenticated || activeUpload != null) return
        val next = queue.firstOrNull { it.state == "QUEUED" } ?: return
        val blob = File(next.blobPath)
        if (!blob.exists()) {
            queue.remove(next)
            saveManifestLocked()
            emitSnapshots()
            pumpNextUploadLocked()
            return
        }
        next.state = "UPLOADING"
        next.error = ""
        activeUpload = next
        emitSnapshots()

        val meta = buildString {
            append("{\"upload_id\":\"").append(jsonEsc(next.uploadId))
            append("\",\"scope\":\"").append(jsonEsc(next.scope))
            append("\",\"rel_path\":\"").append(jsonEsc(next.fileName))
            append("\",\"mime\":\"").append(jsonEsc(next.mime))
            append("\",\"sha256\":\"").append(jsonEsc(next.sha256))
            if (next.linkKind.isNotBlank() && next.linkId.isNotBlank()) {
                append("\",\"link_kind\":\"").append(jsonEsc(next.linkKind))
                append("\",\"link_id\":\"").append(jsonEsc(next.linkId))
            }
            append("\"}")
        }
        activeUploadReqId = client.sendVaultBlobReq(
            op = VwpProtocol.VBLOB_PUT_INIT,
            offset = 0L,
            totalSize = next.totalSize,
            metaJson = meta,
        )
        if (activeUploadReqId == 0) {
            next.state = "QUEUED"
            activeUpload = null
            emitSnapshots()
        }
    }

    private fun handleUploadRespLocked(msg: VwpProtocol.VaultBlobRespMsg) {
        val job = activeUpload ?: return
        if (msg.reqId != activeUploadReqId) return

        if (!msg.ok) {
            val root = RosieJson.parseObject(msg.metaJson)
            val err = RosieJson.str(root, "error", "Server rejected upload")
            job.state = "FAILED"
            job.error = err
            activeUpload = null
            activeUploadReqId = 0
            saveManifestLocked()
            emitSnapshots()
            callbacks.onUploadFailed(job.fileName, err)
            pumpNextUploadLocked()
            return
        }

        when (msg.op) {
            VwpProtocol.VBLOB_PUT_INIT, VwpProtocol.VBLOB_PUT_CHUNK -> {
                job.bytesAcked = msg.offset.coerceIn(0L, job.totalSize)
                emitSnapshots()
                if (job.bytesAcked >= job.totalSize) {
                    val meta = "{\"upload_id\":\"${jsonEsc(job.uploadId)}\"}"
                    activeUploadReqId = client.sendVaultBlobReq(
                        op = VwpProtocol.VBLOB_PUT_COMMIT,
                        offset = job.totalSize,
                        totalSize = job.totalSize,
                        metaJson = meta,
                    )
                } else {
                    sendNextChunkLocked(job)
                }
            }

            VwpProtocol.VBLOB_PUT_COMMIT -> {
                val root = RosieJson.parseObject(msg.metaJson)
                val fileId = RosieJson.str(root, "file_id")
                val linkMeeting = if (job.linkKind == "meeting") job.linkId else ""
                queue.remove(job)
                File(job.blobPath).delete()
                activeUpload = null
                activeUploadReqId = 0
                saveManifestLocked()
                emitSnapshots()
                callbacks.onUploadCommitted(job.fileName, fileId, linkMeeting)
                pumpNextUploadLocked()
            }
        }
    }

    private fun sendNextChunkLocked(job: QueuedJob) {
        val blob = File(job.blobPath)
        if (!blob.exists()) {
            job.state = "FAILED"
            job.error = "Local staged file missing"
            activeUpload = null
            activeUploadReqId = 0
            saveManifestLocked()
            emitSnapshots()
            return
        }
        val remaining = (job.totalSize - job.bytesAcked).coerceAtLeast(0L)
        val take = minOf(CHUNK_SIZE.toLong(), remaining).toInt()
        val buf = ByteArray(take)
        try {
            RandomAccessFile(blob, "r").use { raf ->
                raf.seek(job.bytesAcked)
                raf.readFully(buf)
            }
            val meta = "{\"upload_id\":\"${jsonEsc(job.uploadId)}\"}"
            activeUploadReqId = client.sendVaultBlobReq(
                op = VwpProtocol.VBLOB_PUT_CHUNK,
                offset = job.bytesAcked,
                totalSize = job.totalSize,
                metaJson = meta,
                data = buf,
            )
            if (activeUploadReqId == 0) {
                job.state = "QUEUED"
                activeUpload = null
                emitSnapshots()
            }
        } catch (t: Throwable) {
            job.state = "FAILED"
            job.error = t.message ?: "Chunk read error"
            activeUpload = null
            activeUploadReqId = 0
            saveManifestLocked()
            emitSnapshots()
            callbacks.onUploadFailed(job.fileName, job.error)
        }
    }

    private fun handleDownloadRespLocked(msg: VwpProtocol.VaultBlobRespMsg) {
        val dl = activeDownload ?: return
        if (msg.reqId != activeDownloadReqId) return
        if (!msg.ok) {
            runCatching { dl.fos.close() }
            dl.outFile.delete()
            activeDownload = null
            activeDownloadReqId = 0
            val root = RosieJson.parseObject(msg.metaJson)
            callbacks.onDownloadFailed(dl.title, RosieJson.str(root, "error", "Download failed"))
            return
        }
        try {
            if (msg.data.isNotEmpty()) {
                dl.fos.write(msg.data)
            }
            dl.offset = msg.offset
            dl.totalSize = msg.totalSize
            val root = RosieJson.parseObject(msg.metaJson)
            val eof = RosieJson.bool(root, "eof", dl.offset >= dl.totalSize)
            if (eof || msg.data.isEmpty()) {
                dl.fos.flush()
                dl.fos.close()
                activeDownload = null
                activeDownloadReqId = 0
                callbacks.onDownloadComplete(dl.outFile, dl.mime, dl.title)
            } else {
                val meta = "{\"file_id\":\"${jsonEsc(dl.fileId)}\"}"
                activeDownloadReqId = client.sendVaultBlobReq(
                    op = VwpProtocol.VBLOB_GET_CHUNK,
                    offset = dl.offset,
                    totalSize = CHUNK_SIZE.toLong(),
                    metaJson = meta,
                )
            }
        } catch (t: Throwable) {
            runCatching { dl.fos.close() }
            dl.outFile.delete()
            activeDownload = null
            activeDownloadReqId = 0
            callbacks.onDownloadFailed(dl.title, t.message ?: "Write error")
        }
    }

    private fun loadManifestLocked() {
        if (!manifestFile.exists()) return
        val raw = runCatching { manifestFile.readText() }.getOrNull() ?: return
        val root = RosieJson.parseObject(raw) ?: return
        queue.clear()
        for (item in RosieJson.arr(root, "uploads")) {
            val path = RosieJson.str(item, "blobPath")
            if (path.isBlank() || !File(path).exists()) continue
            queue.add(
                QueuedJob(
                    uploadId = RosieJson.str(item, "uploadId"),
                    fileName = RosieJson.str(item, "fileName"),
                    mime = RosieJson.str(item, "mime", "application/octet-stream"),
                    scope = RosieJson.str(item, "scope", "private"),
                    totalSize = RosieJson.long(item, "totalSize", 0L),
                    sha256 = RosieJson.str(item, "sha256"),
                    linkKind = RosieJson.str(item, "linkKind"),
                    linkId = RosieJson.str(item, "linkId"),
                    blobPath = path,
                    bytesAcked = 0L,
                    state = "QUEUED",
                ),
            )
        }
    }

    private fun saveManifestLocked() {
        val sb = StringBuilder(512)
        sb.append("{\"uploads\":[")
        queue.forEachIndexed { idx, j ->
            if (idx > 0) sb.append(',')
            sb.append("{\"uploadId\":\"").append(jsonEsc(j.uploadId))
                .append("\",\"fileName\":\"").append(jsonEsc(j.fileName))
                .append("\",\"mime\":\"").append(jsonEsc(j.mime))
                .append("\",\"scope\":\"").append(jsonEsc(j.scope))
                .append("\",\"totalSize\":").append(j.totalSize)
                .append(",\"sha256\":\"").append(jsonEsc(j.sha256))
                .append("\",\"linkKind\":\"").append(jsonEsc(j.linkKind))
                .append("\",\"linkId\":\"").append(jsonEsc(j.linkId))
                .append("\",\"blobPath\":\"").append(jsonEsc(j.blobPath))
                .append("\"}")
        }
        sb.append("]}")
        val tmp = File(stageDir, "pending_uploads.json.tmp")
        runCatching {
            tmp.writeText(sb.toString())
            if (!tmp.renameTo(manifestFile)) {
                manifestFile.writeText(sb.toString())
                tmp.delete()
            }
        }
    }

    private fun emitSnapshots() {
        callbacks.onPendingUploadsChanged(pendingSnapshots())
    }

    fun resolveDisplayName(uri: Uri): String {
        runCatching {
            appContext.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { c ->
                if (c.moveToFirst()) {
                    val name = c.getString(0)
                    if (!name.isNullOrBlank()) return name
                }
            }
        }
        val last = uri.lastPathSegment?.substringAfterLast('/')?.substringAfterLast(':')
        return if (!last.isNullOrBlank()) last else "shared_${System.currentTimeMillis()}.bin"
    }

    fun shutdown() {
        ioExecutor.shutdownNow()
    }

    companion object {
        private const val CHUNK_SIZE = 65536

        private fun sanitizeFilename(raw: String): String {
            val cleaned = raw.replace('\\', '_').replace('/', '_').replace("..", "_").trim()
            return if (cleaned.isBlank()) "document.bin" else cleaned.take(180)
        }

        private fun guessMime(name: String): String {
            val ext = name.substringAfterLast('.', "").lowercase()
            return when (ext) {
                "md", "markdown" -> "text/markdown"
                "txt", "log" -> "text/plain"
                "pdf" -> "application/pdf"
                "docx" -> "application/vnd.openxmlformats-officedocument.wordprocessingml.document"
                "xlsx" -> "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet"
                "pptx" -> "application/vnd.openxmlformats-officedocument.presentationml.presentation"
                "png" -> "image/png"
                "jpg", "jpeg" -> "image/jpeg"
                "json" -> "application/json"
                "csv" -> "text/csv"
                else -> "application/octet-stream"
            }
        }

        private fun jsonEsc(s: String): String = buildString(s.length + 8) {
            for (ch in s) {
                when (ch) {
                    '"' -> append("\\\"")
                    '\\' -> append("\\\\")
                    '\n' -> append("\\n")
                    '\r' -> append("\\r")
                    '\t' -> append("\\t")
                    else -> if (ch.code >= 0x20) append(ch)
                }
            }
        }
    }
}
