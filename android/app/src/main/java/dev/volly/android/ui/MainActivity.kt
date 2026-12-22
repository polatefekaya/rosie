package dev.volly.android.ui

import android.Manifest
import android.app.Activity
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.RadialGradient
import android.graphics.Shader
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.os.Bundle
import android.provider.Settings
import android.text.InputType
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.inputmethod.InputMethodManager
import android.widget.EditText
import android.widget.FrameLayout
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
 * Minimalist Smoked-Obsidian Volly Companion App matching Linux Volly's visual language:
 *  - Zero boxed cards, zero stroke borders, zero stock checkboxes, zero explanation clutter
 *  - Soft top-edge 3-color ambient glow over pure OLED obsidian (#06080D)
 *  - Frosted pill actions & clean flat Title / Value rows
 */
class MainActivity : AppCompatActivity() {

    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main)
    private lateinit var prefs: VollyPrefs
    private var cfg: VollyConfigData = VollyConfigData()

    private lateinit var glowBackdrop: AmbientGlowView
    private lateinit var statusDot: View
    private lateinit var statusText: TextView
    private lateinit var hostInput: EditText
    private lateinit var portInput: EditText

    private lateinit var kbEnableVal: TextView
    private lateinit var kbSwitchVal: TextView
    private lateinit var micVal: TextView
    private lateinit var cleanupVal: TextView
    private lateinit var codecVal: TextView
    private lateinit var langVal: TextView
    private lateinit var previewVal: TextView
    private lateinit var cmdsVal: TextView
    private lateinit var inputModeVal: TextView
    private lateinit var hapticsVal: TextView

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
            applyPairingString(res.data?.getStringExtra(QrScanActivity.EXTRA_URI))
        }
    }

    private val permLauncher = registerForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) {
        refreshUi()
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        prefs = VollyPrefs(this)
        cfg = prefs.load()

        setContentView(buildUi())
        handleIncomingIntent(intent)
        refreshUi()
        if (cfg.isConfigured) runProbe()
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        handleIncomingIntent(intent)
    }

    override fun onResume() {
        super.onResume()
        refreshUi()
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
        val frame = FrameLayout(this).apply {
            setBackgroundColor(Color.rgb(6, 8, 13))
        }

        // Authentic Volly top-edge 3-color ambient glow
        glowBackdrop = AmbientGlowView(this).apply {
            layoutParams = FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                (260f * dp).toInt(),
                Gravity.TOP,
            )
        }
        frame.addView(glowBackdrop)

        val scroll = ScrollView(this).apply {
            isFillViewport = true
            isVerticalScrollBarEnabled = false
        }
        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding((24f * dp).toInt(), (44f * dp).toInt(), (24f * dp).toInt(), (40f * dp).toInt())
        }

        // Minimal Hero: centered wordmark + floating glass status pill
        root.addView(TextView(this).apply {
            text = "Volly"
            textSize = 26f
            gravity = Gravity.CENTER
            letterSpacing = 0.03f
            typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
            setTextColor(Color.rgb(245, 248, 255))
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            ).apply { bottomMargin = (14f * dp).toInt() }
        })

        val pillWrap = LinearLayout(this).apply {
            gravity = Gravity.CENTER
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            ).apply { bottomMargin = (28f * dp).toInt() }
        }
        val statusPill = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding((16f * dp).toInt(), (9f * dp).toInt(), (18f * dp).toInt(), (9f * dp).toInt())
            background = pillBg(dp, Color.argb(225, 16, 21, 30), 24f)
            setOnClickListener { if (cfg.isConfigured) runProbe() }
        }
        statusDot = View(this).apply {
            background = GradientDrawable().apply {
                shape = GradientDrawable.OVAL
                setColor(Color.rgb(100, 116, 139))
            }
            layoutParams = LinearLayout.LayoutParams((7f * dp).toInt(), (7f * dp).toInt()).apply {
                marginEnd = (9f * dp).toInt()
            }
        }
        statusText = TextView(this).apply {
            text = if (cfg.isConfigured) cfg.host else "Unpaired"
            textSize = 13f
            typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
            setTextColor(Color.rgb(220, 232, 248))
        }
        statusPill.addView(statusDot)
        statusPill.addView(statusText)
        pillWrap.addView(statusPill)
        root.addView(pillWrap)

        // Primary Action Pills: Scan QR & Paste Link (zero harsh borders!)
        val pairRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            ).apply { bottomMargin = (16f * dp).toInt() }
        }
        pairRow.addView(makePillBtn("Scan QR", dp, accent = true) {
            if (ContextCompat.checkSelfPermission(this, Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED) {
                qrLauncher.launch(Intent(this, QrScanActivity::class.java))
            } else {
                permLauncher.launch(arrayOf(Manifest.permission.CAMERA))
            }
        }.apply {
            (layoutParams as LinearLayout.LayoutParams).marginEnd = (10f * dp).toInt()
        })
        pairRow.addView(makePillBtn("Paste Link", dp, accent = false) {
            val cm = getSystemService(CLIPBOARD_SERVICE) as? ClipboardManager
            applyPairingString(cm?.primaryClip?.getItemAt(0)?.coerceToText(this)?.toString())
        })
        root.addView(pairRow)

        // Sleek borderless destination bar (Host + Port + Connect)
        val destRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding((14f * dp).toInt(), (4f * dp).toInt(), (6f * dp).toInt(), (4f * dp).toInt())
            background = pillBg(dp, Color.argb(215, 14, 18, 26), 16f)
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                (48f * dp).toInt(),
            ).apply { bottomMargin = (28f * dp).toInt() }
        }
        hostInput = EditText(this).apply {
            hint = "Host"
            setHintTextColor(Color.rgb(88, 102, 124))
            setTextColor(Color.rgb(236, 243, 252))
            textSize = 14f
            isSingleLine = true
            background = null
            setPadding(0, 0, (8f * dp).toInt(), 0)
            layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f)
        }
        portInput = EditText(this).apply {
            hint = "7878"
            inputType = InputType.TYPE_CLASS_NUMBER
            setHintTextColor(Color.rgb(88, 102, 124))
            setTextColor(Color.rgb(172, 188, 210))
            textSize = 14f
            gravity = Gravity.CENTER
            isSingleLine = true
            background = null
            layoutParams = LinearLayout.LayoutParams((56f * dp).toInt(), ViewGroup.LayoutParams.MATCH_PARENT)
        }
        val connectBtn = TextView(this).apply {
            text = "Connect"
            gravity = Gravity.CENTER
            textSize = 13f
            typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
            setTextColor(Color.rgb(138, 198, 255))
            setPadding((14f * dp).toInt(), (8f * dp).toInt(), (14f * dp).toInt(), (8f * dp).toInt())
            background = pillBg(dp, Color.argb(220, 22, 32, 48), 12f)
            setOnClickListener {
                val h = hostInput.text.toString().trim()
                val p = portInput.text.toString().toIntOrNull() ?: 7878
                cfg = cfg.copy(host = h, port = p.coerceIn(1, 65535))
                prefs.save(cfg)
                runProbe()
            }
        }
        destRow.addView(hostInput)
        destRow.addView(portInput)
        destRow.addView(connectBtn)
        root.addView(destRow)

        // Clean borderless setting rows — Title left, Value right, ZERO descriptions!
        root.addView(makeSectionLabel("System", dp))
        kbEnableVal = addRow(root, "Keyboard", "Enable", dp) {
            startActivity(Intent(Settings.ACTION_INPUT_METHOD_SETTINGS))
        }.second
        kbSwitchVal = addRow(root, "Active Input", "Switch", dp) {
            (getSystemService(INPUT_METHOD_SERVICE) as? InputMethodManager)?.showInputMethodPicker()
        }.second
        micVal = addRow(root, "Microphone", "Allow", dp) {
            permLauncher.launch(arrayOf(Manifest.permission.RECORD_AUDIO))
        }.second

        root.addView(makeSectionLabel("Dictation", dp))
        cleanupVal = addRow(root, "Cleanup", "", dp) {
            val cur = cleanupOrder.indexOf(cfg.cleanupMode).let { if (it < 0) 0 else it }
            cfg = cfg.copy(cleanupMode = cleanupOrder[(cur + 1) % cleanupOrder.size])
            prefs.save(cfg); refreshUi()
        }.second
        codecVal = addRow(root, "Codec", "", dp) {
            val cur = codecOrder.indexOf(cfg.codecPref.lowercase()).let { if (it < 0) 0 else it }
            cfg = cfg.copy(codecPref = codecOrder[(cur + 1) % codecOrder.size])
            prefs.save(cfg); refreshUi()
        }.second
        langVal = addRow(root, "Language", "", dp) {
            val next = if (cfg.lang.equals("en", ignoreCase = true)) "tr" else "en"
            cfg = cfg.copy(lang = next)
            prefs.save(cfg); refreshUi()
        }.second
        previewVal = addRow(root, "Captions", "", dp) {
            cfg = cfg.copy(previewEnabled = !cfg.previewEnabled)
            prefs.save(cfg); refreshUi()
        }.second
        cmdsVal = addRow(root, "Commands", "", dp) {
            val next = !cfg.commandsEnabled
            cfg = cfg.copy(commandsEnabled = next, trailingSend = next)
            prefs.save(cfg); refreshUi()
        }.second
        inputModeVal = addRow(root, "Mic Trigger", "", dp) {
            cfg = cfg.copy(holdToTalk = !cfg.holdToTalk)
            prefs.save(cfg); refreshUi()
        }.second
        hapticsVal = addRow(root, "Haptics", "", dp) {
            cfg = cfg.copy(haptics = !cfg.haptics)
            prefs.save(cfg); refreshUi()
        }.second

        scroll.addView(root)
        frame.addView(scroll)
        return frame
    }

    private fun applyPairingString(raw: String?) {
        val parsed = VollyPairUri.parse(raw)
        if (parsed == null) {
            setStatus("Invalid link", ok = false)
            return
        }
        cfg = prefs.applyPairUri(parsed)
        refreshUi()
        runProbe()
    }

    private fun refreshUi() {
        if (hostInput.text.toString() != cfg.host) hostInput.setText(cfg.host)
        if (portInput.text.toString() != cfg.port.toString()) portInput.setText(cfg.port.toString())

        val isTr = cfg.lang.equals("tr", ignoreCase = true)
        glowBackdrop.setCrimson(isTr)
        val accent = if (isTr) Color.rgb(255, 118, 128) else Color.rgb(122, 186, 255)
        val dim = Color.rgb(126, 140, 162)

        val imm = getSystemService(INPUT_METHOD_SERVICE) as? InputMethodManager
        val kbEnabled = imm?.enabledInputMethodList?.any { it.packageName == packageName } == true
        kbEnableVal.text = if (kbEnabled) "Enabled" else "Enable"
        kbEnableVal.setTextColor(if (kbEnabled) Color.rgb(74, 222, 128) else accent)

        val defIme = Settings.Secure.getString(contentResolver, Settings.Secure.DEFAULT_INPUT_METHOD) ?: ""
        val kbActive = defIme.startsWith("$packageName/")
        kbSwitchVal.text = if (kbActive) "Active" else "Switch"
        kbSwitchVal.setTextColor(if (kbActive) Color.rgb(74, 222, 128) else accent)

        val micOk = ContextCompat.checkSelfPermission(this, Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED
        micVal.text = if (micOk) "Ready" else "Allow"
        micVal.setTextColor(if (micOk) Color.rgb(74, 222, 128) else accent)

        cleanupVal.text = cleanupLabels.getOrElse(cfg.cleanupMode) { "Polished" }
        cleanupVal.setTextColor(accent)

        codecVal.text = when (cfg.codecPref.lowercase()) {
            "pcm16" -> "PCM16"
            "opus" -> "Opus"
            else -> "Auto"
        }
        codecVal.setTextColor(accent)

        langVal.text = cfg.lang.uppercase()
        langVal.setTextColor(accent)

        previewVal.text = if (cfg.previewEnabled) "On" else "Off"
        previewVal.setTextColor(if (cfg.previewEnabled) accent else dim)

        cmdsVal.text = if (cfg.commandsEnabled) "On" else "Off"
        cmdsVal.setTextColor(if (cfg.commandsEnabled) accent else dim)

        inputModeVal.text = if (cfg.holdToTalk) "Hold" else "Tap"
        inputModeVal.setTextColor(accent)

        hapticsVal.text = if (cfg.haptics) "On" else "Off"
        hapticsVal.setTextColor(if (cfg.haptics) accent else dim)
    }

    private fun runProbe() {
        setStatus("Connecting…", ok = null)
        val snap = cfg
        scope.launch {
            val res = withContext(Dispatchers.IO) { VollyClient.probe(snap, 3500L) }
            if (res.ok) {
                setStatus(String.format("%s · %.0f ms", res.serverModel.ifBlank { snap.host }, res.rttMs), ok = true)
            } else {
                setStatus(res.error.ifBlank { "Offline" }, ok = false)
            }
        }
    }

    private fun setStatus(msg: String, ok: Boolean?) {
        statusText.text = msg
        val dotColor = when (ok) {
            true -> Color.rgb(52, 211, 153)
            false -> Color.rgb(248, 113, 113)
            null -> Color.rgb(251, 191, 36)
        }
        (statusDot.background as? GradientDrawable)?.setColor(dotColor)
    }

    private fun makeSectionLabel(title: String, dp: Float): TextView = TextView(this).apply {
        text = title.uppercase()
        textSize = 11f
        letterSpacing = 0.12f
        typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
        setTextColor(Color.rgb(96, 110, 132))
        setPadding((4f * dp).toInt(), (18f * dp).toInt(), 0, (6f * dp).toInt())
    }

    private fun addRow(
        parent: LinearLayout,
        title: String,
        initialVal: String,
        dp: Float,
        onClick: () -> Unit,
    ): Pair<LinearLayout, TextView> {
        val row = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding((6f * dp).toInt(), (14f * dp).toInt(), (6f * dp).toInt(), (14f * dp).toInt())
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            )
            setOnClickListener { onClick() }
        }
        val lbl = TextView(this).apply {
            text = title
            textSize = 15.5f
            setTextColor(Color.rgb(232, 238, 248))
            layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        }
        val valView = TextView(this).apply {
            text = initialVal
            textSize = 14.5f
            typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
            setTextColor(Color.rgb(122, 186, 255))
        }
        row.addView(lbl)
        row.addView(valView)
        parent.addView(row)

        // Ultra-subtle 1px obsidian hairline separator (no boxed outlines!)
        parent.addView(View(this).apply {
            setBackgroundColor(Color.argb(18, 255, 255, 255))
            layoutParams = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 1)
        })
        return row to valView
    }

    private fun makePillBtn(label: String, dp: Float, accent: Boolean, onClick: () -> Unit): TextView = TextView(this).apply {
        text = label
        gravity = Gravity.CENTER
        textSize = 14.5f
        typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
        setTextColor(if (accent) Color.rgb(248, 251, 255) else Color.rgb(218, 229, 245))
        setPadding(0, (13f * dp).toInt(), 0, (13f * dp).toInt())
        background = if (accent) {
            GradientDrawable(
                GradientDrawable.Orientation.LEFT_RIGHT,
                intArrayOf(Color.rgb(37, 99, 235), Color.rgb(99, 102, 241)),
            ).apply { cornerRadius = 24f * dp }
        } else {
            pillBg(dp, Color.argb(230, 17, 22, 32), 24f)
        }
        layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        setOnClickListener { onClick() }
    }

    private fun pillBg(dp: Float, color: Int, radiusDp: Float): GradientDrawable = GradientDrawable().apply {
        setColor(color)
        cornerRadius = radiusDp * dp
    }

    private class AmbientGlowView(context: Context) : View(context) {
        private val paint = Paint(Paint.ANTI_ALIAS_FLAG)
        private var crimson = false

        fun setCrimson(c: Boolean) {
            if (crimson != c) {
                crimson = c
                invalidate()
            }
        }

        override fun onDraw(canvas: Canvas) {
            val w = width.toFloat()
            val h = height.toFloat()
            if (w <= 0f || h <= 0f) return
            val c1 = if (crimson) Color.argb(92, 232, 30, 52) else Color.argb(88, 56, 189, 248)
            val c2 = if (crimson) Color.argb(46, 255, 77, 90) else Color.argb(46, 99, 102, 241)
            paint.shader = RadialGradient(
                w * 0.5f, -h * 0.15f, w * 0.78f,
                intArrayOf(c1, c2, Color.TRANSPARENT),
                floatArrayOf(0f, 0.45f, 1f),
                Shader.TileMode.CLAMP,
            )
            canvas.drawRect(0f, 0f, w, h, paint)
        }
    }
}
