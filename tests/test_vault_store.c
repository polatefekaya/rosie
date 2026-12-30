/* Exhaustive Pure-C17 ASan/UBSan Test Suite for Rosie Server-Centric Drop-Vault & SQLite Core.
 *
 * Tests EVERY durability, security, extraction, FTS5/RRF, linking, Trash/Restore,
 * per-profile agent_prompt, and VWP binary blob invariant across Linux & Windows MinGW.
 */
#ifndef _WIN32
  #ifndef _POSIX_C_SOURCE
    #define _POSIX_C_SOURCE 200809L
  #endif
#endif

#include "core/rosie_authz.h"
#include "core/rosie_base.h"
#include "core/rosie_config.h"
#include "core/rosie_db.h"
#include "core/rosie_doc_extract.h"
#include "core/rosie_pqc.h"
#include "core/rosie_speaker.h"
#include "core/rosie_vault_store.h"
#include "core/rosie_vault_ui.h"
#include "core/rosie_vwp.h"

#include <miniz.h>
#include <sqlite3.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
  #include <direct.h>
  #include <windows.h>
#else
  #include <unistd.h>
#endif

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg) do { \
    if (cond) { \
        g_pass++; \
    } else { \
        fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
        g_fail++; \
    } \
} while (0)

static void make_temp_dir(char out[256], const char *tag) {
    uint8_t rnd[6];
    (void)rosie_csprng(rnd, sizeof(rnd));
    char hex[13];
    rosie_hex_encode(rnd, sizeof(rnd), hex);
    hex[12] = '\0';
#ifdef _WIN32
    const char *tmp = getenv("TEMP");
    if (!tmp || !*tmp) tmp = ".";
    snprintf(out, 256u, "%s\\rosie_vt_%s_%s", tmp, tag, hex);
#else
    snprintf(out, 256u, "/tmp/rosie_vt_%s_%s", tag, hex);
#endif
    (void)rosie_fs_mkdir_p(out);
}

static RosieAuthzCtx make_owner_authz(const char *data_dir) {
    RosieAuthzCtx ctx;
    rosie_authz_ctx_init(&ctx, "owner", ROSIE_ROLE_OWNER, data_dir);
    return ctx;
}

/* ---------- 1. SQLite WAL Core, Migrations & Integrity ---------- */
static void test_db_wal_schema_and_quick_check(void) {
    RosieDb mem;
    CHECK(rosie_db_open(&mem, ":memory:"), "open :memory: DB");
    CHECK(rosie_db_schema_version(&mem) == ROSIE_DB_SCHEMA_VERSION, "memory schema version == 1");
    CHECK(rosie_db_quick_check(&mem), "memory quick_check ok");
    rosie_db_close(&mem);

    char dir[256];
    make_temp_dir(dir, "db");
    char *dbp = rosie_fs_join(dir, "test.sqlite");
    RosieDb disk;
    CHECK(rosie_db_open(&disk, dbp), "open disk WAL DB");
    CHECK(rosie_db_schema_version(&disk) == ROSIE_DB_SCHEMA_VERSION, "disk schema version == 1");
    CHECK(rosie_db_quick_check(&disk), "disk quick_check ok");
    rosie_db_close(&disk);

    /* Reopen existing DB -> idempotent migration */
    CHECK(rosie_db_open(&disk, dbp), "reopen existing WAL DB");
    CHECK(rosie_db_schema_version(&disk) == ROSIE_DB_SCHEMA_VERSION, "reopen preserves schema v1");
    rosie_db_close(&disk);
    free(dbp);
}

/* ---------- 2. Resumable Upload Saga, Idempotency & SHA-256 Verification ---------- */
static void test_upload_saga_resumable_idempotent_and_sha_verify(void) {
    char dir[256];
    make_temp_dir(dir, "saga");
    RosieVaultStore vs;
    CHECK(rosie_vault_store_open(&vs, dir, NULL), "open vault store");
    RosieAuthzCtx owner = make_owner_authz(dir);

    const char *body = "# Design Spec\n\nChunked resilient upload payload with Turkish: \xC4\xB0stanbul.\n";
    size_t len = strlen(body);
    char sha[65];
    rosie_sha256_hex((const uint8_t *)body, len, sha);

    uint64_t br = 999u;
    CHECK(rosie_vault_put_init(&vs, &owner, "up_001", "private", "specs/design.md",
                               "text/markdown", (uint64_t)len, sha, -1,
                               NULL, NULL, &br), "put_init succeeds");
    CHECK(br == 0u, "initial bytes_received == 0");

    /* Chunk 0: first 20 bytes */
    CHECK(rosie_vault_put_chunk(&vs, "up_001", 0u, (const uint8_t *)body, 20u, &br), "chunk 0 ok");
    CHECK(br == 20u, "bytes_received == 20");

    /* Duplicate retry of chunk 0 -> idempotent no-op! */
    CHECK(rosie_vault_put_chunk(&vs, "up_001", 0u, (const uint8_t *)body, 20u, &br), "duplicate chunk 0 idempotent");
    CHECK(br == 20u, "bytes_received stays 20 after duplicate retry");

    /* Out-of-order gap chunk -> strictly rejected */
    CHECK(!rosie_vault_put_chunk(&vs, "up_001", 30u, (const uint8_t *)(body + 30), 5u, &br), "gap chunk rejected");

    /* Idempotent resume via PUT_INIT + PUT_STATUS */
    char st[16] = {0};
    CHECK(rosie_vault_put_status(&vs, "up_001", &br, st), "put_status found");
    CHECK(br == 20u && strcmp(st, "OPEN") == 0, "put_status reports 20 / OPEN");
    uint64_t br2 = 0u;
    CHECK(rosie_vault_put_init(&vs, &owner, "up_001", "private", "specs/design.md",
                               "text/markdown", (uint64_t)len, sha, -1, NULL, NULL, &br2), "put_init resume ok");
    CHECK(br2 == 20u, "put_init resume returns 20");

    /* Premature commit before all bytes arrive -> rejected */
    char fid[40] = {0}, err[192] = {0};
    CHECK(!rosie_vault_put_commit(&vs, &owner, "up_001", fid, err), "premature commit rejected");

    /* Final chunk + commit */
    CHECK(rosie_vault_put_chunk(&vs, "up_001", 20u, (const uint8_t *)(body + 20), len - 20u, &br), "final chunk ok");
    CHECK(br == (uint64_t)len, "all bytes staged");
    CHECK(rosie_vault_put_commit(&vs, &owner, "up_001", fid, err), "put_commit succeeds");
    CHECK(fid[0] != '\0', "committed file_id non-empty");

    /* Tampered SHA-256 must be rejected on commit! */
    const char *bad_sha = "0000000000000000000000000000000000000000000000000000000000000000";
    CHECK(rosie_vault_put_init(&vs, &owner, "up_bad", "private", "specs/bad.md",
                               NULL, (uint64_t)len, bad_sha, 0, NULL, NULL, &br), "init bad sha");
    CHECK(rosie_vault_put_chunk(&vs, "up_bad", 0u, (const uint8_t *)body, len, &br), "chunk bad sha");
    CHECK(!rosie_vault_put_commit(&vs, &owner, "up_bad", fid, err), "commit rejects bad SHA-256");
    CHECK(rosie_vault_put_abort(&vs, "up_bad"), "abort bad upload cleans stage");

    /* Verify bad.md never touched the vault directory */
    char *bad_disk = rosie_fs_join3(dir, "files", "owner/specs/bad.md");
    CHECK(!rosie_fs_exists(bad_disk), "rejected upload never written to vault");
    free(bad_disk);

    rosie_vault_store_close(&vs);
}

/* ---------- 3. Optional RSE2 Encryption (Default OFF) & Tamper Rejection ---------- */
static void test_rse2_optional_encryption_default_off_and_tamper_detection(void) {
    char dir[256];
    make_temp_dir(dir, "enc");
    RosieVaultStore vs;
    CHECK(rosie_vault_store_open(&vs, dir, NULL), "open vault store");
    CHECK(!vs.encrypt_by_default, "encryption defaults to OFF (opt-in)");

    uint8_t key[32];
    for (int i = 0; i < 32; i++) key[i] = (uint8_t)(0xA5u ^ (unsigned)i);
    rosie_vault_store_set_enc_key(&vs, key);
    RosieAuthzCtx owner = make_owner_authz(dir);

    /* Default OFF -> stored as plain human-readable file on disk */
    const char *plain_txt = "Plain readable note on server disk.";
    char fid_plain[40] = {0}, err[192] = {0};
    CHECK(rosie_vault_ingest_bytes(&vs, &owner, "private", "plain.txt", NULL,
                                   (const uint8_t *)plain_txt, strlen(plain_txt),
                                   -1, NULL, NULL, fid_plain, err), "ingest plain default");
    char *plain_disk = rosie_fs_join3(dir, "files", "owner/plain.txt");
    size_t rlen = 0u;
    char *disk_bytes = rosie_fs_read_file(plain_disk, &rlen);
    CHECK(disk_bytes && rlen == strlen(plain_txt) && memcmp(disk_bytes, plain_txt, rlen) == 0,
          "plain file readable directly on disk");
    free(disk_bytes);
    free(plain_disk);

    /* Opt-in ON -> sealed with RSE2 envelope on disk, transparently readable via API */
    rosie_vault_store_set_encrypt_default(&vs, true);
    const char *sec_txt = "Top secret contract terms for Q4.";
    char fid_enc[40] = {0};
    CHECK(rosie_vault_ingest_bytes(&vs, &owner, "private", "secret.md", NULL,
                                   (const uint8_t *)sec_txt, strlen(sec_txt),
                                   -1, NULL, NULL, fid_enc, err), "ingest encrypted");
    char *enc_disk = rosie_fs_join3(dir, "files", "owner/secret.md.enc");
    char *enc_raw = rosie_fs_read_file(enc_disk, &rlen);
    CHECK(enc_raw && rlen > 52u && memcmp(enc_raw, "RSE2", 4u) == 0, "encrypted file uses RSE2 header on disk");
    CHECK(strstr(enc_raw + 4, "Top secret") == NULL, "plaintext absent on disk");

    /* Outbox indexes encrypted file transparently & streaming download returns exact plaintext */
    CHECK(rosie_vault_drain_jobs(&vs, &owner, 16u) >= 2u, "drained outbox for plain + encrypted");
    uint8_t dl[128] = {0};
    size_t n_read = 0u;
    uint64_t total_sz = 0u;
    CHECK(rosie_vault_get_chunk(&vs, &owner, fid_enc, 0u, dl, sizeof(dl), &n_read, &total_sz), "download encrypted");
    CHECK(n_read == strlen(sec_txt) && memcmp(dl, sec_txt, n_read) == 0, "decrypted chunk matches exact plaintext");

    /* Tamper 1 byte in ciphertext -> strict GCM authentication failure! */
    enc_raw[rlen - 5u] ^= 0x42;
    CHECK(rosie_fs_write_atomic(enc_disk, enc_raw, rlen), "tamper encrypted disk bytes");
    CHECK(!rosie_vault_get_chunk(&vs, &owner, fid_enc, 0u, dl, sizeof(dl), &n_read, &total_sz),
          "tampered RSE2 ciphertext rejected");

    free(enc_raw);
    free(enc_disk);
    rosie_vault_store_close(&vs);
}

/* ---------- 4. Path Traversal, Hidden Files & Role ACL Enforcement ---------- */
static void test_authz_acl_and_path_traversal_blocked(void) {
    char dir[256];
    make_temp_dir(dir, "acl");
    RosieVaultStore vs;
    CHECK(rosie_vault_store_open(&vs, dir, NULL), "open acl vault");
    RosieAuthzCtx owner = make_owner_authz(dir);
    RosieAuthzCtx guest;
    rosie_authz_ctx_init(&guest, "guest", ROSIE_ROLE_CONTACT, dir);

    char fid[40], err[192];
    const uint8_t data[] = "hello";
    CHECK(!rosie_vault_ingest_bytes(&vs, &owner, "private", "../escape.txt", NULL, data, 5u, 0, NULL, NULL, fid, err),
          "block .. traversal");
    CHECK(!rosie_vault_ingest_bytes(&vs, &owner, "private", "/etc/passwd", NULL, data, 5u, 0, NULL, NULL, fid, err),
          "block absolute path");
    CHECK(!rosie_vault_ingest_bytes(&vs, &owner, "private", ".access.toml", NULL, data, 5u, 0, NULL, NULL, fid, err),
          "block hidden .access.toml write");
    CHECK(!rosie_vault_ingest_bytes(&vs, &guest, "private", "note.txt", NULL, data, 5u, 0, NULL, NULL, fid, err),
          "block CONTACT role write");

    /* Owner writes private file -> CONTACT role cannot list or search it */
    CHECK(rosie_vault_ingest_bytes(&vs, &owner, "private", "diary.md", NULL, data, 5u, 0, NULL, NULL, fid, err),
          "owner write succeeds");
    (void)rosie_vault_drain_jobs(&vs, &owner, 8u);
    RosieVaultFileRecord recs[4];
    CHECK(rosie_vault_list_files(&vs, &guest, "all", false, recs, 4u) == 0u, "guest cannot list owner files");
    RosieVaultSearchHit hits[4];
    CHECK(rosie_vault_search(&vs, &guest, NULL, "hello", NULL, NULL, hits, 4u) == 0u, "guest cannot search owner files");

    rosie_vault_store_close(&vs);
}

/* ---------- 5. md4c Markdown TOC Tree & PageIndex Section Reader ---------- */
static void test_md4c_markdown_toc_tree_and_section_reader(void) {
    char dir[256];
    make_temp_dir(dir, "md4c");
    RosieVaultStore vs;
    CHECK(rosie_vault_store_open(&vs, dir, NULL), "open md4c vault");
    RosieAuthzCtx owner = make_owner_authz(dir);

    const char *md_doc =
        "# Architecture\n"
        "High-level overview of Rosie.\n\n"
        "## Storage Engine\n"
        "Uses vendored SQLite WAL mode.\n\n"
        "### Outbox Queue\n"
        "Crash-safe transactional outbox with leases.\n\n"
        "## \xC4\xB0" "stanbul Notes\n"
        "\xC3\x87\xC3\xB6" "z\xC3\xBC" "m \xC3\xB6" "nerisi ve \xC5\x9F" "ehir plan\xC4\xB1.\n";

    char fid[40] = {0}, err[192] = {0};
    CHECK(rosie_vault_ingest_bytes(&vs, &owner, "private", "arch.md", "text/markdown",
                                   (const uint8_t *)md_doc, strlen(md_doc),
                                   0, NULL, NULL, fid, err), "ingest md");
    CHECK(rosie_vault_drain_jobs(&vs, &owner, 8u) == 1u, "extracted md via md4c");

    char *out_md = NULL;
    RosieVaultSectionMeta *secs = NULL;
    size_t n_secs = 0u;
    CHECK(rosie_vault_read_text(&vs, &owner, fid, &out_md, &secs, &n_secs), "read_text ok");
    CHECK(n_secs == 4u, "exact 4 TOC sections parsed by md4c");
    if (n_secs == 4u) {
        CHECK(secs[0].level == 1 && secs[0].parent_ord == -1 && strcmp(secs[0].title, "Architecture") == 0, "sec0 H1");
        CHECK(secs[1].level == 2 && secs[1].parent_ord == 0  && strcmp(secs[1].title, "Storage Engine") == 0, "sec1 H2 under H1");
        CHECK(secs[2].level == 3 && secs[2].parent_ord == 1  && strcmp(secs[2].title, "Outbox Queue") == 0, "sec2 H3 under H2");
        CHECK(secs[3].level == 2 && secs[3].parent_ord == 0, "sec3 H2 under H1");

        char *sec_body = NULL;
        CHECK(rosie_vault_read_section(&vs, &owner, fid, secs[2].section_id, &sec_body), "read_section H3 ok");
        CHECK(sec_body && strstr(sec_body, "transactional outbox") != NULL, "section body matches H3 content");
        free(sec_body);
    }
    free(out_md);
    free(secs);

    /* Turkish ASCII-folded FTS5 query finds UTF-8 Turkish text! */
    RosieVaultSearchHit hits[4];
    size_t nh = rosie_vault_search(&vs, &owner, NULL, "cozum sehir", NULL, NULL, hits, 4u);
    CHECK(nh >= 1u && strcmp(hits[0].file_id, fid) == 0, "Turkish diacritic-folded FTS5 search matches");

    rosie_vault_store_close(&vs);
}

/* ---------- 6. miniz + yxml Real OOXML (.docx / .xlsx / .pptx) Extraction ---------- */
static bool make_zip_mem(const char **names, const char **contents, size_t n, uint8_t **out, size_t *out_len) {
    mz_zip_archive z;
    memset(&z, 0, sizeof(z));
    if (!mz_zip_writer_init_heap(&z, 0, 4096)) return false;
    for (size_t i = 0u; i < n; i++) {
        if (!mz_zip_writer_add_mem(&z, names[i], contents[i], strlen(contents[i]), MZ_BEST_SPEED)) {
            mz_zip_writer_end(&z);
            return false;
        }
    }
    void *buf = NULL;
    size_t sz = 0u;
    bool ok = mz_zip_writer_finalize_heap_archive(&z, &buf, &sz) != 0;
    mz_zip_writer_end(&z);
    if (!ok || !buf) { free(buf); return false; }
    *out     = (uint8_t *)buf;
    *out_len = sz;
    return true;
}

static void test_miniz_yxml_ooxml_docx_xlsx_pptx(void) {
    char dir[256];
    make_temp_dir(dir, "ooxml");
    RosieVaultStore vs;
    CHECK(rosie_vault_store_open(&vs, dir, NULL), "open ooxml vault");
    RosieAuthzCtx owner = make_owner_authz(dir);

    /* Real .docx */
    const char *docx_names[] = { "word/document.xml" };
    const char *docx_xml[] = {
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<w:document><w:body>"
        "<w:p><w:pPr><w:pStyle w:val=\"Heading1\"/></w:pPr><w:r><w:t>Project Roadmap</w:t></w:r></w:p>"
        "<w:p><w:r><w:t>Deliver C17 SQLite &amp; FTS5 reliably.</w:t></w:r></w:p>"
        "<w:p><w:pPr><w:pStyle w:val=\"Heading2\"/></w:pPr><w:r><w:t>Budget</w:t></w:r></w:p>"
        "<w:p><w:r><w:t>Zero external SaaS dependencies.</w:t></w:r></w:p>"
        "</w:body></w:document>"
    };
    uint8_t *zbuf = NULL;
    size_t zlen = 0u;
    CHECK(make_zip_mem(docx_names, docx_xml, 1u, &zbuf, &zlen), "build test .docx zip");
    char fid_docx[40] = {0}, err[192] = {0};
    CHECK(rosie_vault_ingest_bytes(&vs, &owner, "private", "roadmap.docx", NULL,
                                   zbuf, zlen, 0, NULL, NULL, fid_docx, err), "ingest .docx");
    free(zbuf);

    /* Real .xlsx */
    const char *xlsx_names[] = { "xl/sharedStrings.xml", "xl/worksheets/sheet1.xml" };
    const char *xlsx_xml[] = {
        "<?xml version=\"1.0\"?><sst><si><t>Quarter</t></si><si><t>Revenue</t></si><si><t>Q4</t></si></sst>",
        "<?xml version=\"1.0\"?><worksheet><sheetData>"
        "<row><c t=\"s\"><v>0</v></c><c t=\"s\"><v>1</v></c></row>"
        "<row><c t=\"s\"><v>2</v></c><c><v>95000</v></c></row>"
        "</sheetData></worksheet>"
    };
    CHECK(make_zip_mem(xlsx_names, xlsx_xml, 2u, &zbuf, &zlen), "build test .xlsx zip");
    char fid_xlsx[40] = {0};
    CHECK(rosie_vault_ingest_bytes(&vs, &owner, "shared", "finance.xlsx", NULL,
                                   zbuf, zlen, 0, NULL, NULL, fid_xlsx, err), "ingest .xlsx");
    free(zbuf);

    /* Real .pptx */
    const char *pptx_names[] = { "ppt/slides/slide1.xml" };
    const char *pptx_xml[] = {
        "<?xml version=\"1.0\"?><p:sld><p:cSld><p:spTree><p:sp><p:txBody>"
        "<a:p><a:r><a:t>Keynote Launch Deck</a:t></a:r></a:p>"
        "</p:txBody></p:sp></p:spTree></p:cSld></p:sld>"
    };
    CHECK(make_zip_mem(pptx_names, pptx_xml, 1u, &zbuf, &zlen), "build test .pptx zip");
    char fid_pptx[40] = {0};
    CHECK(rosie_vault_ingest_bytes(&vs, &owner, "private", "deck.pptx", NULL,
                                   zbuf, zlen, 0, NULL, NULL, fid_pptx, err), "ingest .pptx");
    free(zbuf);

    CHECK(rosie_vault_drain_jobs(&vs, &owner, 16u) == 3u, "drained all 3 OOXML jobs");

    char *md = NULL;
    RosieVaultSectionMeta *secs = NULL;
    size_t ns = 0u;
    CHECK(rosie_vault_read_text(&vs, &owner, fid_docx, &md, &secs, &ns), "read docx text");
    CHECK(ns == 2u && strcmp(secs[0].title, "Project Roadmap") == 0 && strcmp(secs[1].title, "Budget") == 0,
          "docx headings extracted into TOC");
    CHECK(md && strstr(md, "C17 SQLite & FTS5") != NULL, "yxml decoded &amp; cleanly");
    free(md);
    free(secs);

    RosieVaultSearchHit hits[4];
    CHECK(rosie_vault_search(&vs, &owner, NULL, "95000 Revenue", NULL, NULL, hits, 4u) >= 1u, "xlsx indexed in FTS5");
    CHECK(rosie_vault_search(&vs, &owner, NULL, "Keynote Launch", NULL, NULL, hits, 4u) >= 1u, "pptx indexed in FTS5");

    rosie_vault_store_close(&vs);
}

/* ---------- 7. Dead-Letter Isolation, Lease Crash Recovery & Startup Reconciler ---------- */
static void test_dead_letter_lease_recovery_and_reconciler(void) {
    char dir[256];
    make_temp_dir(dir, "dlq");
    RosieVaultStore vs;
    CHECK(rosie_vault_store_open(&vs, dir, NULL), "open dlq vault");
    RosieAuthzCtx owner = make_owner_authz(dir);

    /* Corrupted .docx (not a valid ZIP) -> fails 3 attempts -> DEAD_LETTER, raw file preserved! */
    const uint8_t garbage[] = "NOT_A_ZIP_CORRUPTED_BINARY_PAYLOAD";
    char fid_bad[40] = {0}, err[192] = {0};
    CHECK(rosie_vault_ingest_bytes(&vs, &owner, "private", "broken.docx", NULL,
                                   garbage, sizeof(garbage) - 1u, 0, NULL, NULL, fid_bad, err),
          "ingest corrupted docx");

    int64_t t = rosie_time_wall_secs() + 1000;
    for (int attempt = 0; attempt < 3; attempt++) {
        bool did = false;
        CHECK(rosie_vault_process_next_job(&vs, &owner, t, &did) && did, "process failing attempt");
        t += 500;
    }

    RosieVaultFileRecord rec;
    CHECK(rosie_vault_get_file(&vs, &owner, fid_bad, &rec), "failed file still visible");
    CHECK(rec.index_state == ROSIE_VINDEX_FAILED && rec.index_error[0] != '\0', "marked FAILED with error");

    /* Original raw bytes MUST still be 100% lossless and downloadable! */
    uint8_t dl[64] = {0};
    size_t nr = 0u;
    uint64_t tot = 0u;
    CHECK(rosie_vault_get_chunk(&vs, &owner, fid_bad, 0u, dl, sizeof(dl), &nr, &tot), "corrupted raw bytes preserved");
    CHECK(nr == sizeof(garbage) - 1u && memcmp(dl, garbage, nr) == 0, "lossless raw download after DLQ");

    /* User-triggered retry puts it back in PENDING */
    CHECK(rosie_vault_retry_index(&vs, fid_bad), "retry_index requeues file");
    CHECK(rosie_vault_get_file(&vs, &owner, fid_bad, &rec) && rec.index_state == ROSIE_VINDEX_PENDING,
          "retry sets index_state back to PENDING");

    /* Simulate a crashed worker leaving an expired RUNNING lease */
    CHECK(rosie_db_exec(&vs.db,
            "UPDATE vault_outbox_jobs SET state='RUNNING', attempts=1, lease_until_s=100 WHERE state='PENDING';",
            NULL, 0u), "simulate crashed lease");
    CHECK(rosie_vault_reclaim_expired_leases(&vs, 999999) >= 1u, "reclaim_expired_leases recovers crashed job");

    /* Startup Reconciler: drop an external file directly on disk (bypassing API) -> auto-adopted! */
    char *ext_path = rosie_fs_join3(dir, "files", "owner/syncthing_dropped.md");
    const char *ext_txt = "# Synced Externally\nReconciler must adopt this automatically.\n";
    CHECK(rosie_fs_write_atomic(ext_path, ext_txt, strlen(ext_txt)), "write external file directly");

    RosieVaultReconcileStats rstats;
    CHECK(rosie_vault_reconcile(&vs, &owner, &rstats), "reconcile ok");
    CHECK(rstats.adopted == 1u, "reconciler auto-adopted external disk file");
    (void)rosie_vault_drain_jobs(&vs, &owner, 16u);
    RosieVaultSearchHit hits[4];
    CHECK(rosie_vault_search(&vs, &owner, NULL, "adopt automatically", NULL, NULL, hits, 4u) >= 1u,
          "adopted file immediately indexed and searchable");

    /* Delete backing file externally -> reconciler flags missing instead of crashing */
    CHECK(rosie_fs_unlink(ext_path), "remove backing file externally");
    CHECK(rosie_vault_reconcile(&vs, &owner, &rstats), "reconcile detects missing");
    CHECK(rstats.missing >= 1u, "reconciler flagged missing file");

    free(ext_path);
    rosie_vault_store_close(&vs);
}

/* ---------- 8. Deterministic RRF Embedder, Meeting Linking & Soft-Delete Trash ---------- */
static bool stub_embed(void *ctx, const char *text, float *vec_out, uint32_t dim) {
    (void)ctx;
    memset(vec_out, 0, dim * sizeof(float));
    /* Deterministic 4-dim semantic stub: dim0=alpha, dim1=rocket */
    if (rosie_str_contains_ci(text, "rocket") || rosie_str_contains_ci(text, "propulsion")) vec_out[1] = 1.0f;
    else vec_out[0] = 1.0f;
    return true;
}

static void test_rrf_meeting_links_and_trash_restore(void) {
    char dir[256];
    make_temp_dir(dir, "links");
    RosieVaultStore vs;
    CHECK(rosie_vault_store_open(&vs, dir, NULL), "open links vault");
    RosieAuthzCtx owner = make_owner_authz(dir);

    char fid1[40] = {0}, fid2[40] = {0}, err[192] = {0};
    const char *d1 = "# Engine Notes\nEngine test engine test engine baseline.\n";
    const char *d2 = "# Propulsion Brief\nEngine propulsion rocket telemetry launch.\n";
    CHECK(rosie_vault_ingest_bytes(&vs, &owner, "private", "engine.md", NULL,
                                   (const uint8_t *)d1, strlen(d1), 0,
                                   "meeting", "mtg_42", fid1, err), "ingest linked to mtg_42");
    CHECK(rosie_vault_ingest_bytes(&vs, &owner, "private", "rocket.md", NULL,
                                   (const uint8_t *)d2, strlen(d2), 0,
                                   NULL, NULL, fid2, err), "ingest second file");
    CHECK(rosie_vault_drain_jobs(&vs, &owner, 8u) == 2u, "drained 2 jobs");

    /* RRF hybrid search with stub embedder boosts rocket.md for "engine rocket" */
    RosieEmbedder emb = { .name = "stub", .dim = 4u, .ctx = NULL, .embed = stub_embed };
    RosieVaultSearchHit hits[4];
    size_t nh = rosie_vault_search(&vs, &owner, &emb, "engine rocket", NULL, NULL, hits, 4u);
    CHECK(nh == 2u && strcmp(hits[0].file_id, fid2) == 0, "RRF boosts semantically aligned doc");

    /* Meeting-scoped search sees ONLY files linked to mtg_42 */
    CHECK(rosie_vault_search(&vs, &owner, NULL, "engine", NULL, "mtg_42", hits, 4u) == 1u &&
          strcmp(hits[0].file_id, fid1) == 0, "meeting-scoped search restricts to linked files");

    /* Link fid2 to mtg_42 -> format meeting context includes both files */
    CHECK(rosie_vault_link(&vs, "meeting", "mtg_42", "file", fid2, "references"), "link fid2 to mtg_42");
    RosieVaultFileRecord linked[4];
    CHECK(rosie_vault_list_linked_files(&vs, &owner, "meeting", "mtg_42", linked, 4u) == 2u, "2 linked files");

    char ctx_buf[2048] = {0};
    CHECK(rosie_vault_format_meeting_context(&vs, &owner, "mtg_42", ctx_buf, sizeof(ctx_buf)) > 0u,
          "meeting context digest formatted");
    CHECK(strstr(ctx_buf, "engine.md") != NULL && strstr(ctx_buf, "rocket.md") != NULL,
          "meeting context contains both linked files");

    CHECK(rosie_vault_unlink(&vs, "meeting", "mtg_42", "file", fid2), "unlink fid2");
    CHECK(rosie_vault_list_linked_files(&vs, &owner, "meeting", "mtg_42", linked, 4u) == 1u, "1 linked file left");

    /* Soft-delete Trash -> hidden from active list & search -> Restore -> back & searchable! */
    CHECK(rosie_vault_trash_file(&vs, &owner, fid1), "trash fid1");
    CHECK(rosie_vault_list_files(&vs, &owner, "all", false, linked, 4u) == 1u, "1 active file after trash");
    CHECK(rosie_vault_list_files(&vs, &owner, "all", true, linked, 4u) == 1u &&
          strcmp(linked[0].file_id, fid1) == 0, "fid1 appears in Trash");
    CHECK(rosie_vault_search(&vs, &owner, NULL, "baseline", NULL, NULL, hits, 4u) == 0u,
          "trashed file excluded from FTS5");

    CHECK(rosie_vault_restore_file(&vs, &owner, fid1), "restore fid1 from Trash");
    (void)rosie_vault_drain_jobs(&vs, &owner, 8u);
    CHECK(rosie_vault_search(&vs, &owner, NULL, "baseline", NULL, NULL, hits, 4u) == 1u,
          "restored file re-indexed and searchable");

    /* Permanent purge removes file + links */
    CHECK(rosie_vault_trash_file(&vs, &owner, fid1), "trash fid1 again");
    CHECK(rosie_vault_purge_trashed(&vs, &owner, fid1, 0) == 1u, "purge fid1");
    CHECK(rosie_vault_list_files(&vs, &owner, "all", true, linked, 4u) == 0u, "trash empty after purge");
    CHECK(rosie_vault_list_linked_files(&vs, &owner, "meeting", "mtg_42", linked, 4u) == 0u,
          "links cleaned up on purge");

    rosie_vault_store_close(&vs);
}

/* ---------- 9. Per-Profile Agent Prompt & Config Encryption Toggle ---------- */
static void test_profile_agent_prompt_and_config_toggle(void) {
    char dir[256];
    make_temp_dir(dir, "prof");
    char *spk_path = rosie_fs_join(dir, "speakers.json");

    RosieSpeakerVault v;
    rosie_spk_vault_init(&v);
    float emb[32];
    for (int i = 0; i < 32; i++) emb[i] = (i == 0) ? 1.0f : 0.0f;
    CHECK(rosie_spk_vault_enroll(&v, "Polat", "dsp32", emb, 32u), "enroll Polat");
    const char *prompt = "Prefer concise C17 solutions; never suggest borders; reply in Turkish when spoken to in Turkish.";
    CHECK(rosie_spk_vault_set_agent_prompt(&v, "Polat", prompt), "set agent_prompt");
    CHECK(rosie_spk_vault_save(&v, spk_path), "save speakers.json");
    rosie_spk_vault_clear(&v);

    RosieSpeakerVault v2;
    rosie_spk_vault_init(&v2);
    CHECK(rosie_spk_vault_load(&v2, spk_path), "reload speakers.json");
    CHECK(v2.count == 1u && strcmp(v2.items[0].agent_prompt, prompt) == 0, "agent_prompt survived JSON round-trip");
    rosie_spk_vault_clear(&v2);
    free(spk_path);

    char *cfg_path = rosie_fs_join(dir, "config.toml");
    RosieConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    rosie_config_load(&cfg, cfg_path, NULL, NULL);
    CHECK(!cfg.vault_encrypt_default, "config vault_encrypt_default defaults false");
    cfg.vault_encrypt_default = true;
    CHECK(rosie_config_save_privacy(cfg_path, &cfg), "save config with vault_encrypt_default=true");
    rosie_config_clear(&cfg);

    RosieConfig cfg2;
    memset(&cfg2, 0, sizeof(cfg2));
    rosie_config_load(&cfg2, cfg_path, NULL, NULL);
    CHECK(cfg2.vault_encrypt_default == true, "reloaded config preserves vault_encrypt_default=true");
    rosie_config_clear(&cfg2);
    free(cfg_path);
}

/* ---------- 10. VWP Binary Blob Protocol Round-Trip & Shared ViewModel ---------- */
static void test_vwp_blob_protocol_and_ui_model(void) {
    char dir[256];
    make_temp_dir(dir, "vwp");
    RosieVaultStore vs;
    CHECK(rosie_vault_store_open(&vs, dir, NULL), "open vwp vault");
    RosieAuthzCtx owner = make_owner_authz(dir);

    /* Wire encode/decode roundtrip + truncation rejection */
    uint8_t payload_data[128];
    for (size_t i = 0u; i < sizeof(payload_data); i++) payload_data[i] = (uint8_t)(i * 3u + 7u);

    VwpVaultBlobReqMsg req;
    memset(&req, 0, sizeof(req));
    req.req_id     = 42u;
    req.op         = VWP_VBLOB_PUT_CHUNK;
    req.offset     = 65536u;
    req.total_size = 131072u;
    rosie_strlcpy(req.meta_json, "{\"upload_id\":\"u99\"}", sizeof(req.meta_json));
    req.data     = payload_data;
    req.data_len = sizeof(payload_data);

    VwpBuf frame;
    vwp_buf_init(&frame, 512u);
    CHECK(vwp_encode_vault_blob_req(&frame, 7u, &req), "encode VWP_MSG_VAULT_BLOB_REQ");
    VwpHeader hdr;
    CHECK(vwp_decode_header(frame.data, frame.len, &hdr) && hdr.type == VWP_MSG_VAULT_BLOB_REQ, "header type 0x23");

    VwpVaultBlobReqMsg dec;
    CHECK(vwp_decode_vault_blob_req(frame.data + VWP_HDR_SIZE, frame.len - VWP_HDR_SIZE, &dec), "decode blob req");
    CHECK(dec.req_id == 42u && dec.op == VWP_VBLOB_PUT_CHUNK && dec.offset == 65536u &&
          dec.data_len == sizeof(payload_data) && memcmp(dec.data, payload_data, sizeof(payload_data)) == 0,
          "decoded blob req byte-exact");
    vwp_vault_blob_req_clear(&dec);

    /* Truncated frame must be rejected cleanly with zero leaks */
    CHECK(!vwp_decode_vault_blob_req(frame.data + VWP_HDR_SIZE, frame.len - VWP_HDR_SIZE - 10u, &dec),
          "truncated blob req rejected");
    vwp_buf_clear(&frame);

    /* Full E2E chunked PUT -> COMMIT -> GET via rosie_vault_handle_vwp_blob() */
    const char *doc_txt = "# Remote Drop\nUploaded from Android Share Sheet in chunks!\n";
    size_t dlen = strlen(doc_txt);
    char sha[65];
    rosie_sha256_hex((const uint8_t *)doc_txt, dlen, sha);

    VwpVaultBlobReqMsg r_init = { .req_id = 1u, .op = VWP_VBLOB_PUT_INIT, .total_size = (uint64_t)dlen };
    snprintf(r_init.meta_json, sizeof(r_init.meta_json),
             "{\"upload_id\":\"mob1\",\"scope\":\"private\",\"rel_path\":\"mobile/drop.md\",\"sha256\":\"%s\"}", sha);
    VwpVaultBlobRespMsg resp;
    memset(&resp, 0, sizeof(resp));
    CHECK(rosie_vault_handle_vwp_blob(&vs, &owner, &r_init, &resp) && resp.ok, "VWP PUT_INIT");
    vwp_vault_blob_resp_clear(&resp);

    VwpVaultBlobReqMsg r_c1 = { .req_id = 2u, .op = VWP_VBLOB_PUT_CHUNK, .offset = 0u,
                                .data = (uint8_t *)doc_txt, .data_len = 16u };
    rosie_strlcpy(r_c1.meta_json, "{\"upload_id\":\"mob1\"}", sizeof(r_c1.meta_json));
    memset(&resp, 0, sizeof(resp));
    CHECK(rosie_vault_handle_vwp_blob(&vs, &owner, &r_c1, &resp) && resp.ok && resp.offset == 16u, "VWP PUT_CHUNK 1");
    vwp_vault_blob_resp_clear(&resp);

    VwpVaultBlobReqMsg r_c2 = { .req_id = 3u, .op = VWP_VBLOB_PUT_CHUNK, .offset = 16u,
                                .data = (uint8_t *)(doc_txt + 16), .data_len = (uint32_t)(dlen - 16u) };
    rosie_strlcpy(r_c2.meta_json, "{\"upload_id\":\"mob1\"}", sizeof(r_c2.meta_json));
    memset(&resp, 0, sizeof(resp));
    CHECK(rosie_vault_handle_vwp_blob(&vs, &owner, &r_c2, &resp) && resp.ok && resp.offset == (uint64_t)dlen, "VWP PUT_CHUNK 2");
    vwp_vault_blob_resp_clear(&resp);

    VwpVaultBlobReqMsg r_com = { .req_id = 4u, .op = VWP_VBLOB_PUT_COMMIT };
    rosie_strlcpy(r_com.meta_json, "{\"upload_id\":\"mob1\"}", sizeof(r_com.meta_json));
    memset(&resp, 0, sizeof(resp));
    CHECK(rosie_vault_handle_vwp_blob(&vs, &owner, &r_com, &resp) && resp.ok, "VWP PUT_COMMIT");
    char fid[40] = {0};
    CHECK(rosie_json_get_str(resp.meta_json, "file_id", fid, sizeof(fid)) && fid[0], "VWP COMMIT returns file_id");
    vwp_vault_blob_resp_clear(&resp);

    /* Streaming GET_CHUNK via VWP */
    VwpVaultBlobReqMsg r_get = { .req_id = 5u, .op = VWP_VBLOB_GET_CHUNK, .offset = 0u, .total_size = 4096u };
    snprintf(r_get.meta_json, sizeof(r_get.meta_json), "{\"file_id\":\"%s\"}", fid);
    memset(&resp, 0, sizeof(resp));
    CHECK(rosie_vault_handle_vwp_blob(&vs, &owner, &r_get, &resp) && resp.ok, "VWP GET_CHUNK ok");
    CHECK(resp.data_len == dlen && memcmp(resp.data, doc_txt, dlen) == 0, "VWP GET_CHUNK byte-exact");
    vwp_vault_blob_resp_clear(&resp);

    /* Desktop ViewModel & JSON serializers */
    RosieVaultUiModel ui;
    rosie_dv_ui_init(&ui);
    rosie_dv_ui_refresh(&ui, &vs, &owner);
    CHECK(ui.file_count == 1u && ui.selected_idx == 0, "Desktop ViewModel refreshed 1 file");

    char jbuf[4096] = {0};
    CHECK(rosie_vault_format_files_json(&vs, &owner, "all", false, jbuf, sizeof(jbuf)) > 10u &&
          strstr(jbuf, "drop.md") != NULL, "files JSON includes drop.md");
    CHECK(rosie_vault_format_reader_json(&vs, &owner, fid, jbuf, sizeof(jbuf)) &&
          strstr(jbuf, "Remote Drop") != NULL, "reader JSON includes extracted markdown + TOC");

    rosie_vault_store_close(&vs);
}

int main(void) {
    printf("=== Rosie Server-Centric Drop-Vault & SQLite Core Test Suite ===\n");
    test_db_wal_schema_and_quick_check();
    test_upload_saga_resumable_idempotent_and_sha_verify();
    test_rse2_optional_encryption_default_off_and_tamper_detection();
    test_authz_acl_and_path_traversal_blocked();
    test_md4c_markdown_toc_tree_and_section_reader();
    test_miniz_yxml_ooxml_docx_xlsx_pptx();
    test_dead_letter_lease_recovery_and_reconciler();
    test_rrf_meeting_links_and_trash_restore();
    test_profile_agent_prompt_and_config_toggle();
    test_vwp_blob_protocol_and_ui_model();

    printf("Passed: %d | Failed: %d\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
