package dev.volly.android.ui

import android.Manifest
import android.app.Activity
import android.content.ClipboardManager
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.os.Bundle
import android.provider.Settings
import android.text.InputType
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.inputmethod.InputMethodManager
import android.widget.CheckBox
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import androidx.core.content.ContextCompat
import dev.volly.android.net.VollyClient
import dev.volly.android.net.VollyConfigData
import dev.volly.android.net.VollyPairUri
import dev.volly.android.net.VollyPrefs
import dev.volly.android.net.VwpProtocol
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/**
 * Minimal Smoked-Obsidian Volly Companion Settings App:
 *  - Scan Desktop QR or Paste `volly://` link (connects to ANY destination: LAN, Tailscale, domain)
 *  - Editable Destination Host/Port + Live TLS 1.3 Probe Test
 *  - 1-Tap Keyboard Setup (Enable IME, Switch IME, Mic Permission)
 *  - Clean Per-Session Overrides (Cleanup, Codec, Language, Preview, Commands, Tap/Hold, Haptics)
 */
class MainActivity : AppCompatActivity() {

    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main)
    private lateinit var prefs: VollyPrefs
    private var cfg: VollyConfigData = VollyConfigData()

    private lateinit var statusPill: TextView
    private lateinit var hostInput: EditText
    private lateinit var portInput: EditText
    private lateinit var pinLabel: TextView
    private lateinit var cleanupBtn: TextView
    private lateinit var codecBtn: TextView
    private lateinit var langBtn: TextView
    private lateinit var micBtn: TextView

    private val cleanupLabels = arrayOf("Faithful", "Minimal", "Off", "Polished")
    private val cleanupOrder = intArrayOf(
        VwpProtocol.CLEANUP_POLISHED,
        VwpProtocol.CLEANUP_FAITHFUL,
        VwpProtocol.CLEANUP_MINIMAL,
        VwpProtocol.CLEANUP_OFF,
    )
    private val codecOrder = arrayOf("auto", "pcm16", "opus")

    private val qrLauncher = registerForActivityResult(ActivityResultContracts.StartActivityForResult()) { res ->
        if (res.resultCode == Activity.RESULT_OK) {
            val uri = res.data?.getStringExtra(QrScanActivity.EXTRA_URI)
            applyPairingString(uri)
        }
    }

    private val permLauncher = registerForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) {
        refreshPermissionsUi()
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        prefs = VollyPrefs(this)
        cfg = prefs.load()

        setContentView(buildUi())
        handleIncomingIntent(intent)
        refreshUiFromConfig()
        if (cfg.isConfigured) runProbe()
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        handleIncomingIntent(intent)
    }

    override fun onResume() {
        super.onResume()
        refreshPermissionsUi()
    }

    override fun onDestroy() {
        scope.cancel()
        super.onDestroy()
    }

    private fun handleIncomingIntent(intent: Intent?) {
        val uriStr = intent?.dataString ?: return
        if (uriStr.startsWith("volly://", ignoreCase = true)) {
            applyPairingString(uriStr)
        }
    }

    private fun buildUi(): View {
        val dp = resources.displayMetrics.density
        val scroll = ScrollView(this).apply {
            setBackgroundColor(Color.rgb(7, 9, 13))
            isFillViewport = true
        }
        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding((18f * dp).toInt(), (24f * dp).toInt(), (18f * dp).toInt(), (32f * dp).toInt())
        }

        // Title + live status pill
        root.addView(TextView(this).apply {
            text = "Volly"
            textSize = 28f
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            setTextColor(Color.rgb(242, 247, 255))
        })
        root.addView(TextView(this).apply {
            text = "TLS 1.3 Voice Keyboard"
            textSize = 13f
            setTextColor(Color.rgb(138, 156, 180))
            setPadding(0, (2f * dp).toInt(), 0, (14f * dp).toInt())
        })

        statusPill = TextView(this).apply {
            text = if (cfg.isConfigured) "Checking server..." else "Not paired — scan QR or paste link"
            textSize = 13f
            typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
            setTextColor(Color.rgb(218, 232, 252))
            setPadding((14f * dp).toInt(), (10f * dp).toInt(), (14f * dp).toInt(), (10f * dp).toInt())
            background = cardBg(dp, Color.rgb(14, 20, 30), Color.rgb(42, 62, 92))
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            ).apply { bottomMargin = (16f * dp).toInt() }
        }
        root.addView(statusPill)

        // Card 1: Server Destination & Pairing
        val connCard = makeCard("Server Destination", dp)
        val pairRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            ).apply { bottomMargin = (12f * dp).toInt() }
        }
        pairRow.addView(makeActionBtn("Scan QR", dp, primary = true) {
            if (ContextCompat.checkSelfPermission(this, Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED) {
                qrLauncher.launch(Intent(this, QrScanActivity::class.java))
            } else {
                permLauncher.launch(arrayOf(Manifest.permission.CAMERA))
            }
        })
        pairRow.addView(makeActionBtn("Paste Link", dp, primary = false) {
            val cm = getSystemService(CLIPBOARD_SERVICE) as? ClipboardManager
            val text = cm?.primaryClip?.getItemAt(0)?.coerceToText(this)?.toString()
            applyPairingString(text)
        })
        connCard.addView(pairRow)

        val hostRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            ).apply { bottomMargin = (10f * dp).toInt() }
        }
        hostInput = EditText(this).apply {
            hint = "Host / IP / Tailscale domain"
            setHintTextColor(Color.rgb(100, 116, 139))
            setTextColor(Color.rgb(238, 244, 252))
            textSize = 14f
            isSingleLine = true
            setPadding((12f * dp).toInt(), (10f * dp).toInt(), (12f * dp).toInt(), (10f * dp).toInt())
            background = cardBg(dp, Color.rgb(10, 14, 20), Color.rgb(34, 45, 64))
            layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f).apply {
                marginEnd = (8f * dp).toInt()
            }
        }
        portInput = EditText(this).apply {
            hint = "7878"
            inputType = InputType.TYPE_CLASS_NUMBER
            setHintTextColor(Color.rgb(100, 116, 139))
            setTextColor(Color.rgb(238, 244, 252))
            textSize = 14f
            isSingleLine = true
            setPadding((10f * dp).toInt(), (10f * dp).toInt(), (10f * dp).toInt(), (10f * dp).toInt())
            background = cardBg(dp, Color.rgb(10, 14, 20), Color.rgb(34, 45, 64))
            layoutParams = LinearLayout.LayoutParams((78f * dp).toInt(), ViewGroup.LayoutParams.WRAP_CONTENT)
        }
        hostRow.addView(hostInput)
        hostRow.addView(portInput)
        connCard.addView(hostRow)

        pinLabel = TextView(this).apply {
            textSize = 12f
            setTextColor(Color.rgb(130, 148, 172))
            setPadding(0, 0, 0, (10f * dp).toInt())
        }
        connCard.addView(pinLabel)

        connCard.addView(makeActionBtn("Save & Test Connection", dp, primary = false, fullWidth = true) {
            val h = hostInput.text.toString().trim()
            val p = portInput.text.toString().toIntOrNull() ?: 7878
            cfg = cfg.copy(host = h, port = p.coerceIn(1, 65535))
            prefs.save(cfg)
            runProbe()
        })
        root.addView(connCard)

        // Card 2: Keyboard Setup
        val setupCard = makeCard("Keyboard Setup", dp)
        val setupRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            ).apply { bottomMargin = (8f * dp).toInt() }
        }
        setupRow.addView(makeActionBtn("Enable Keyboard", dp, primary = false) {
            startActivity(Intent(Settings.ACTION_INPUT_METHOD_SETTINGS))
        })
        setupRow.addView(makeActionBtn("Switch Keyboard", dp, primary = false) {
            val imm = getSystemService(INPUT_METHOD_SERVICE) as? InputMethodManager
            imm?.showInputMethodPicker()
        })
        setupCard.addView(setupRow)
        micBtn = makeActionBtn("Grant Microphone Permission", dp, primary = false, fullWidth = true) {
            permLauncher.launch(arrayOf(Manifest.permission.RECORD_AUDIO))
        }
        setupCard.addView(micBtn)
        root.addView(setupCard)

        // Card 3: Session Overrides
        val optsCard = makeCard("Dictation Overrides", dp)
        cleanupBtn = makeCycleRow("Cleanup Mode", dp) {
            val curIdx = cleanupOrder.indexOf(cfg.cleanupMode).let { if (it < 0) 0 else it }
            cfg = cfg.copy(cleanupMode = cleanupOrder[(curIdx + 1) % cleanupOrder.size])
            prefs.save(cfg)
            refreshUiFromConfig()
        }
        codecBtn = makeCycleRow("Audio Codec", dp) {
            val curIdx = codecOrder.indexOf(cfg.codecPref.lowercase()).let { if (it < 0) 0 else it }
            cfg = cfg.copy(codecPref = codecOrder[(curIdx + 1) % codecOrder.size])
            prefs.save(cfg)
            refreshUiFromConfig()
        }
        langBtn = makeCycleRow("Language", dp) {
            val next = if (cfg.lang.equals("en", ignoreCase = true)) "tr" else "en"
            cfg = cfg.copy(lang = next)
            prefs.save(cfg)
            refreshUiFromConfig()
        }
        optsCard.addView(cleanupBtn)
        optsCard.addView(codecBtn)
        optsCard.addView(langBtn)

        optsCard.addView(makeToggle("Live Expressive Captions", cfg.previewEnabled, dp) { on ->
            cfg = cfg.copy(previewEnabled = on); prefs.save(cfg)
        })
        optsCard.addView(makeToggle("Voice Commands (\"send it\", cancel)", cfg.commandsEnabled, dp) { on ->
            cfg = cfg.copy(commandsEnabled = on, trailingSend = on); prefs.save(cfg)
        })
        optsCard.addView(makeToggle("Hold-to-Talk (off = Tap to toggle)", cfg.holdToTalk, dp) { on ->
            cfg = cfg.copy(holdToTalk = on); prefs.save(cfg)
        })
        optsCard.addView(makeToggle("Haptic Feedback", cfg.haptics, dp) { on ->
            cfg = cfg.copy(haptics = on); prefs.save(cfg)
        })
        root.addView(optsCard)

        scroll.addView(root)
        return scroll
    }

    private fun applyPairingString(raw: String?) {
        val parsed = VollyPairUri.parse(raw)
        if (parsed == null) {
            setStatus("Invalid pairing link (expected volly://...)", ok = false)
            return
        }
        cfg = prefs.applyPairUri(parsed)
        refreshUiFromConfig()
        runProbe()
    }

    private fun refreshUiFromConfig() {
        hostInput.setText(cfg.host)
        portInput.setText(cfg.port.toString())
        pinLabel.text = if (cfg.certPin.length >= 16) {
            "SHA-256 Pin: ${cfg.certPin.substring(0, 8)}:${cfg.certPin.substring(8, 16)}…"
        } else {
            "SHA-256 Pin: (unpinned — scan QR or paste full link)"
        }
        val cleanName = cleanupLabels.getOrElse(cfg.cleanupMode) { "Polished" }
        cleanupBtn.text = "Cleanup Mode   ·   $cleanName"
        codecBtn.text = "Audio Codec   ·   ${cfg.codecPref.uppercase()}"
        langBtn.text = "Language   ·   ${cfg.lang.uppercase()}"
        refreshPermissionsUi()
    }

    private fun refreshPermissionsUi() {
        val granted = ContextCompat.checkSelfPermission(this, Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED
        micBtn.text = if (granted) "✓ Microphone Permission Granted" else "Grant Microphone Permission"
    }

    private fun runProbe() {
        setStatus("Testing TLS 1.3 -> ${cfg.host}:${cfg.port} ...", ok = null)
        val snap = cfg
        scope.launch {
            val res = withContext(Dispatchers.IO) { VollyClient.probe(snap, 3500L) }
            if (res.ok) {
                setStatus(
                    String.format(
                        "Connected · %s · %.1f ms · %s",
                        res.tlsVersion.ifBlank { "TLSv1.3" },
                        res.rttMs,
                        res.serverModel.ifBlank { "Volly" },
                    ),
                    ok = true,
                )
            } else {
                setStatus("Offline · ${res.error}", ok = false)
            }
        }
    }

    private fun setStatus(msg: String, ok: Boolean?) {
        val dp = resources.displayMetrics.density
        statusPill.text = msg
        val (bg, border) = when (ok) {
            true -> Color.rgb(12, 34, 28) to Color.rgb(34, 150, 110)
            false -> Color.rgb(38, 16, 22) to Color.rgb(175, 56, 74)
            null -> Color.rgb(14, 20, 30) to Color.rgb(42, 62, 92)
        }
        statusPill.background = cardBg(dp, bg, border)
    }

    private fun makeCard(title: String, dp: Float): LinearLayout {
        return LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding((14f * dp).toInt(), (14f * dp).toInt(), (14f * dp).toInt(), (14f * dp).toInt())
            background = cardBg(dp, Color.rgb(13, 17, 25), Color.rgb(28, 36, 50))
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            ).apply { bottomMargin = (14f * dp).toInt() }
            addView(TextView(context).apply {
                text = title
                textSize = 13f
                typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
                setTextColor(Color.rgb(154, 172, 198))
                setPadding(0, 0, 0, (10f * dp).toInt())
            })
        }
    }

    private fun makeActionBtn(
        label: String,
        dp: Float,
        primary: Boolean,
        fullWidth: Boolean = false,
        onClick: () -> Unit,
    ): TextView {
        return TextView(this).apply {
            text = label
            gravity = Gravity.CENTER
            textSize = 13.5f
            typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
            setTextColor(if (primary) Color.WHITE else Color.rgb(220, 232, 248))
            setPadding((12f * dp).toInt(), (11f * dp).toInt(), (12f * dp).toInt(), (11f * dp).toInt())
            background = cardBg(
                dp,
                if (primary) Color.rgb(45, 108, 223) else Color.rgb(20, 27, 39),
                if (primary) Color.rgb(92, 148, 255) else Color.rgb(38, 50, 70),
            )
            layoutParams = if (fullWidth) {
                LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT,
                ).apply { topMargin = (2f * dp).toInt() }
            } else {
                LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f).apply {
                    marginEnd = (6f * dp).toInt()
                }
            }
            setOnClickListener { onClick() }
        }
    }

    private fun makeCycleRow(label: String, dp: Float, onClick: () -> Unit): TextView {
        return TextView(this).apply {
            text = label
            textSize = 14f
            setTextColor(Color.rgb(232, 240, 250))
            setPadding((12f * dp).toInt(), (10f * dp).toInt(), (12f * dp).toInt(), (10f * dp).toInt())
            background = cardBg(dp, Color.rgb(18, 24, 34), Color.rgb(32, 42, 58))
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            ).apply { bottomMargin = (8f * dp).toInt() }
            setOnClickListener { onClick() }
        }
    }

    private fun makeToggle(label: String, initial: Boolean, dp: Float, onChanged: (Boolean) -> Unit): CheckBox {
        return CheckBox(this).apply {
            text = "  $label"
            isChecked = initial
            textSize = 13.5f
            setTextColor(Color.rgb(222, 232, 246))
            setPadding((4f * dp).toInt(), (6f * dp).toInt(), (4f * dp).toInt(), (6f * dp).toInt())
            setOnCheckedChangeListener { _, checked -> onChanged(checked) }
        }
    }

    private fun cardBg(dp: Float, fill: Int, stroke: Int): GradientDrawable = GradientDrawable().apply {
        setColor(fill)
        cornerRadius = 12f * dp
        setStroke((1f * dp).toInt(), stroke)
    }
}
