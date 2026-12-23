package dev.rosie.android.ui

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
import android.graphics.RectF
import android.graphics.Shader
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.os.Bundle
import android.os.SystemClock
import android.provider.Settings
import android.text.InputType
import android.view.Gravity
import android.view.MotionEvent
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
import dev.rosie.android.net.RosieClient
import dev.rosie.android.net.RosieConfigData
import dev.rosie.android.net.RosiePairUri
import dev.rosie.android.net.RosiePrefs
import dev.rosie.android.net.VwpProtocol
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlin.math.max
import kotlin.math.min
import kotlin.math.pow
import kotlin.math.sin

/**
 * Borderless Smoked-Obsidian Rosie Companion App — 1:1 visual parity with Linux Rosie:
 *  - Full-bleed animated Linux Cairo 3-color ambient glow (`RosieCairoGlow`)
 *  - Centered responsive column (`maxWidth = 440dp` -> never stretches awkwardly on tablets!)
 *  - Live reactive pill preview + instant Theme & Glow selector synced to the Keyboard HUD
 *  - ZERO borders, ZERO divider lines, ZERO green dots, ZERO boxed cards
 */
class MainActivity : AppCompatActivity() {

    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main)
    private lateinit var prefs: RosiePrefs
    private var cfg: RosieConfigData = RosieConfigData()

    private lateinit var glowBackdrop: LiveCairoBackdropView
    private lateinit var previewPill: LivePillPreviewView
    private lateinit var customEditor: CustomThemeEditorView
    private lateinit var statusText: TextView
    private lateinit var hostInput: EditText
    private lateinit var portInput: EditText
    private lateinit var destRow: LinearLayout
    private lateinit var connectBtn: TextView
    private var showManualServer = false
    private val themeChips = ArrayList<TextView>(5)

    private lateinit var glowVal: TextView
    private lateinit var kbEnableVal: TextView
    private lateinit var kbSwitchVal: TextView
    private lateinit var micVal: TextView
    private lateinit var cleanupVal: TextView
    private lateinit var codecVal: TextView
    private lateinit var langVal: TextView
    private lateinit var previewVal: TextView
    private lateinit var cmdsVal: TextView
    private lateinit var inputModeVal: TextView
    private lateinit var autoListenVal: TextView
    private lateinit var hapticsVal: TextView

    private val cleanupLabels = arrayOf("Faithful", "Minimal", "Off", "Polished")
    private val cleanupOrder = intArrayOf(
        VwpProtocol.CLEANUP_POLISHED,
        VwpProtocol.CLEANUP_FAITHFUL,
        VwpProtocol.CLEANUP_MINIMAL,
        VwpProtocol.CLEANUP_OFF,
    )
    private val codecOrder = arrayOf("auto", "pcm16", "opus")
    private val glowSteps = floatArrayOf(1.15f, 1.45f, 0.75f, 0.0f)
    private val glowNames = arrayOf("Vivid", "Bright", "Soft", "Off")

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
        prefs = RosiePrefs(this)
        cfg = prefs.load()
        RosiePalettes.setCustomColors(cfg.customColor0, cfg.customColor1, cfg.customColor2)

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
        cfg = prefs.load()
        RosiePalettes.setCustomColors(cfg.customColor0, cfg.customColor1, cfg.customColor2)
        refreshUi()
        glowBackdrop.setActive(true)
        previewPill.setActive(true)
    }

    override fun onPause() {
        glowBackdrop.setActive(false)
        previewPill.setActive(false)
        super.onPause()
    }

    override fun onDestroy() {
        scope.cancel()
        super.onDestroy()
    }

    private fun handleIncomingIntent(intent: Intent?) {
        val uriStr = intent?.dataString ?: return
        if (uriStr.startsWith("rosie://", ignoreCase = true)) {
            applyPairingString(uriStr)
        }
    }

    private fun buildUi(): View {
        val dp = resources.displayMetrics.density
        val frame = FrameLayout(this).apply {
            setBackgroundColor(Color.rgb(6, 8, 13))
        }

        // Full-bleed animated Linux Cairo flowing 3-color ambient wash (ZERO hard cutoff!)
        glowBackdrop = LiveCairoBackdropView(this).apply {
            layoutParams = FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT,
            )
        }
        frame.addView(glowBackdrop)

        val scroll = ScrollView(this).apply {
            isFillViewport = true
            isVerticalScrollBarEnabled = false
        }

        // Outer centering wrapper so tablets & landscape screens stay sleek & balanced!
        val centerWrap = FrameLayout(this).apply {
            layoutParams = ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            )
        }
        val maxColW = minOf(resources.displayMetrics.widthPixels, (440f * dp).toInt())
        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            setPadding((22f * dp).toInt(), (36f * dp).toInt(), (22f * dp).toInt(), (44f * dp).toInt())
            layoutParams = FrameLayout.LayoutParams(
                maxColW,
                ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.CENTER_HORIZONTAL,
            )
        }

        // 1. Hero: clean wordmark + subtle status subtitle (ZERO green dot!)
        root.addView(TextView(this).apply {
            text = "Rosie"
            textSize = 26f
            gravity = Gravity.CENTER
            letterSpacing = 0.03f
            typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
            setTextColor(Color.rgb(246, 249, 255))
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            ).apply { bottomMargin = (4f * dp).toInt() }
        })

        statusText = TextView(this).apply {
            text = if (cfg.isConfigured) "Connected" else "Not paired"
            textSize = 13.5f
            gravity = Gravity.CENTER
            typeface = Typeface.create("sans-serif", Typeface.NORMAL)
            setTextColor(Color.argb(185, 200, 214, 236))
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            ).apply { bottomMargin = (20f * dp).toInt() }
            setOnClickListener {
                showManualServer = !showManualServer
                destRow.visibility = if (showManualServer) View.VISIBLE else View.GONE
            }
        }
        root.addView(statusText)

        // 2. Live Linux-style Pill Preview (reacts live as you switch themes!)
        previewPill = LivePillPreviewView(this).apply {
            layoutParams = LinearLayout.LayoutParams(
                (236f * dp).toInt(),
                (46f * dp).toInt(),
            ).apply { bottomMargin = (18f * dp).toInt() }
        }
        root.addView(previewPill)

        // 3. Borderless Horizontal Theme Picker (Gemini · Aurora · Sunset · Crimson · Custom)
        val themeRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            ).apply { bottomMargin = (14f * dp).toInt() }
        }
        themeChips.clear()
        for (i in RosiePalettes.NAMES.indices) {
            val name = RosiePalettes.NAMES[i]
            val label = RosiePalettes.LABELS[i]
            val chip = TextView(this).apply {
                text = label
                gravity = Gravity.CENTER
                textSize = 13f
                typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
                setPadding((11f * dp).toInt(), (7f * dp).toInt(), (11f * dp).toInt(), (7f * dp).toInt())
                layoutParams = LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT,
                ).apply {
                    marginStart = (2f * dp).toInt()
                    marginEnd = (2f * dp).toInt()
                }
                setOnClickListener {
                    cfg = cfg.copy(palette = name)
                    prefs.save(cfg)
                    refreshUi()
                }
            }
            themeChips.add(chip)
            themeRow.addView(chip)
        }
        root.addView(themeRow)

        // 3b. Real-time Borderless 3-Color Custom Theme Editor (shown only when Custom is selected!)
        customEditor = CustomThemeEditorView(this).apply {
            visibility = View.GONE
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                (92f * dp).toInt(),
            ).apply { bottomMargin = (16f * dp).toInt() }
            setColors(cfg.customColor0, cfg.customColor1, cfg.customColor2)
            onColorsChanged = { c0, c1, c2, commit ->
                RosiePalettes.setCustomColors(c0, c1, c2)
                cfg = cfg.copy(customColor0 = c0, customColor1 = c1, customColor2 = c2)
                glowBackdrop.setTheme("custom", cfg.glowIntensity)
                previewPill.setTheme("custom")
                if (commit) {
                    prefs.save(cfg)
                    refreshUi()
                }
            }
        }
        root.addView(customEditor)

        // 4. Compact Borderless Pairing Pills (Scan QR · Paste Link)
        val pairRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            ).apply { bottomMargin = (12f * dp).toInt() }
        }
        pairRow.addView(makeGlassPillBtn("Scan QR", dp) {
            if (ContextCompat.checkSelfPermission(this, Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED) {
                qrLauncher.launch(Intent(this, QrScanActivity::class.java))
            } else {
                permLauncher.launch(arrayOf(Manifest.permission.CAMERA))
            }
        }.apply {
            (layoutParams as LinearLayout.LayoutParams).marginEnd = (10f * dp).toInt()
        })
        pairRow.addView(makeGlassPillBtn("Paste Link", dp) {
            val cm = getSystemService(CLIPBOARD_SERVICE) as? ClipboardManager
            applyPairingString(cm?.primaryClip?.getItemAt(0)?.coerceToText(this)?.toString())
        })
        root.addView(pairRow)

        // 5. Collapsible Manual Server Pill (hidden once paired for serene minimalist UX!)
        showManualServer = !cfg.isConfigured
        destRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            visibility = if (showManualServer) View.VISIBLE else View.GONE
            setPadding((16f * dp).toInt(), (4f * dp).toInt(), (6f * dp).toInt(), (4f * dp).toInt())
            background = pillBg(dp, Color.argb(185, 13, 18, 28), 24f)
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                (44f * dp).toInt(),
            ).apply { bottomMargin = (20f * dp).toInt() }
        }
        hostInput = EditText(this).apply {
            hint = "Host"
            setHintTextColor(Color.argb(110, 160, 178, 204))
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
            setHintTextColor(Color.argb(110, 160, 178, 204))
            setTextColor(Color.argb(185, 196, 210, 232))
            textSize = 14f
            gravity = Gravity.CENTER
            isSingleLine = true
            background = null
            layoutParams = LinearLayout.LayoutParams((52f * dp).toInt(), ViewGroup.LayoutParams.MATCH_PARENT)
        }
        connectBtn = TextView(this).apply {
            text = "Connect"
            gravity = Gravity.CENTER
            textSize = 13f
            typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
            setPadding((14f * dp).toInt(), (7f * dp).toInt(), (14f * dp).toInt(), (7f * dp).toInt())
            background = pillBg(dp, Color.argb(190, 20, 28, 44), 18f)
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

        // 6. Clean Borderless Quick-Settings Rows (ZERO divider lines, ZERO borders!)
        glowVal = addRow(root, "Glow", "", dp) {
            val idx = glowSteps.indexOfFirst { kotlin.math.abs(it - cfg.glowIntensity) < 0.05f }
            val next = glowSteps[(if (idx < 0) 0 else idx + 1) % glowSteps.size]
            cfg = cfg.copy(glowIntensity = next)
            prefs.save(cfg); refreshUi()
        }
        kbEnableVal = addRow(root, "Keyboard", "Enable", dp) {
            startActivity(Intent(Settings.ACTION_INPUT_METHOD_SETTINGS))
        }
        kbSwitchVal = addRow(root, "Active Input", "Switch", dp) {
            (getSystemService(INPUT_METHOD_SERVICE) as? InputMethodManager)?.showInputMethodPicker()
        }
        micVal = addRow(root, "Microphone", "Allow", dp) {
            permLauncher.launch(arrayOf(Manifest.permission.RECORD_AUDIO))
        }
        cleanupVal = addRow(root, "Cleanup", "", dp) {
            val cur = cleanupOrder.indexOf(cfg.cleanupMode).let { if (it < 0) 0 else it }
            cfg = cfg.copy(cleanupMode = cleanupOrder[(cur + 1) % cleanupOrder.size])
            prefs.save(cfg); refreshUi()
        }
        langVal = addRow(root, "Language", "", dp) {
            val next = if (cfg.lang.equals("en", ignoreCase = true)) "tr" else "en"
            cfg = cfg.copy(lang = next)
            prefs.save(cfg); refreshUi()
        }
        codecVal = addRow(root, "Audio", "", dp) {
            val cur = codecOrder.indexOf(cfg.codecPref.lowercase()).let { if (it < 0) 0 else it }
            cfg = cfg.copy(codecPref = codecOrder[(cur + 1) % codecOrder.size])
            prefs.save(cfg); refreshUi()
        }
        previewVal = addRow(root, "Captions", "", dp) {
            cfg = cfg.copy(previewEnabled = !cfg.previewEnabled)
            prefs.save(cfg); refreshUi()
        }
        cmdsVal = addRow(root, "Commands", "", dp) {
            val next = !cfg.commandsEnabled
            cfg = cfg.copy(commandsEnabled = next, trailingSend = next)
            prefs.save(cfg); refreshUi()
        }
        inputModeVal = addRow(root, "Mic Trigger", "", dp) {
            cfg = cfg.copy(holdToTalk = !cfg.holdToTalk)
            prefs.save(cfg); refreshUi()
        }
        autoListenVal = addRow(root, "Auto-Listen", "", dp) {
            cfg = cfg.copy(autoListen = !cfg.autoListen)
            prefs.save(cfg); refreshUi()
        }
        hapticsVal = addRow(root, "Haptics", "", dp) {
            cfg = cfg.copy(haptics = !cfg.haptics)
            prefs.save(cfg); refreshUi()
        }

        centerWrap.addView(root)
        scroll.addView(centerWrap)
        frame.addView(scroll)
        return frame
    }

    private fun applyPairingString(raw: String?) {
        val parsed = RosiePairUri.parse(raw)
        if (parsed == null) {
            statusText.text = "Invalid link"
            statusText.setTextColor(Color.rgb(248, 113, 113))
            return
        }
        cfg = prefs.applyPairUri(parsed)
        refreshUi()
        runProbe()
    }

    private fun refreshUi() {
        val dp = resources.displayMetrics.density
        if (hostInput.text.toString() != cfg.host) hostInput.setText(cfg.host)
        if (portInput.text.toString() != cfg.port.toString()) portInput.setText(cfg.port.toString())

        glowBackdrop.setTheme(cfg.palette, cfg.glowIntensity)
        previewPill.setTheme(cfg.palette)
        val isCustom = cfg.palette.equals("custom", ignoreCase = true)
        customEditor.visibility = if (isCustom) View.VISIBLE else View.GONE
        if (isCustom) customEditor.setColors(cfg.customColor0, cfg.customColor1, cfg.customColor2)

        val accent = RosiePalettes.accentColor(cfg.palette)
        val dim = Color.argb(150, 170, 186, 210)
        val ready = Color.rgb(122, 232, 178)

        connectBtn.setTextColor(accent)

        // Update theme selector chips
        for (i in RosiePalettes.NAMES.indices) {
            val selected = cfg.palette.equals(RosiePalettes.NAMES[i], ignoreCase = true)
            val chip = themeChips[i]
            chip.setTextColor(if (selected) Color.rgb(250, 252, 255) else Color.argb(165, 186, 200, 224))
            chip.background = if (selected) {
                pillBg(dp, Color.argb(215, 22, 29, 44), 18f)
            } else {
                null
            }
        }

        val gIdx = glowSteps.indexOfFirst { kotlin.math.abs(it - cfg.glowIntensity) < 0.05f }
        glowVal.text = glowNames.getOrElse(if (gIdx < 0) 0 else gIdx) { "Vivid" }
        glowVal.setTextColor(if (cfg.glowIntensity > 0.01f) accent else dim)

        val imm = getSystemService(INPUT_METHOD_SERVICE) as? InputMethodManager
        val kbEnabled = imm?.enabledInputMethodList?.any { it.packageName == packageName } == true
        kbEnableVal.text = if (kbEnabled) "Enabled" else "Enable"
        kbEnableVal.setTextColor(if (kbEnabled) ready else accent)

        val defIme = Settings.Secure.getString(contentResolver, Settings.Secure.DEFAULT_INPUT_METHOD) ?: ""
        val kbActive = defIme.startsWith("$packageName/")
        kbSwitchVal.text = if (kbActive) "Active" else "Switch"
        kbSwitchVal.setTextColor(if (kbActive) ready else accent)

        val micOk = ContextCompat.checkSelfPermission(this, Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED
        micVal.text = if (micOk) "Ready" else "Allow"
        micVal.setTextColor(if (micOk) ready else accent)

        cleanupVal.text = cleanupLabels.getOrElse(cfg.cleanupMode) { "Polished" }
        cleanupVal.setTextColor(accent)

        codecVal.text = when (cfg.codecPref.lowercase()) {
            "pcm16" -> "Lossless"
            "opus" -> "Compact"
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

        autoListenVal.text = if (cfg.autoListen) "On" else "Off"
        autoListenVal.setTextColor(if (cfg.autoListen) accent else dim)

        hapticsVal.text = if (cfg.haptics) "On" else "Off"
        hapticsVal.setTextColor(if (cfg.haptics) accent else dim)
    }

    private fun runProbe() {
        statusText.text = "Connecting"
        statusText.setTextColor(Color.argb(185, 200, 214, 236))
        val snap = cfg
        scope.launch {
            val res = withContext(Dispatchers.IO) { RosieClient.probe(snap, 3500L) }
            if (res.ok) {
                statusText.text = "Connected"
                statusText.setTextColor(Color.argb(215, 210, 226, 248))
                showManualServer = false
                destRow.visibility = View.GONE
            } else {
                statusText.text = "Offline"
                statusText.setTextColor(Color.rgb(248, 130, 130))
                showManualServer = true
                destRow.visibility = View.VISIBLE
            }
        }
    }

    private fun addRow(
        parent: LinearLayout,
        title: String,
        initialVal: String,
        dp: Float,
        onClick: () -> Unit,
    ): TextView {
        val row = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding((10f * dp).toInt(), (13f * dp).toInt(), (10f * dp).toInt(), (13f * dp).toInt())
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            )
            setOnClickListener { onClick() }
        }
        val lbl = TextView(this).apply {
            text = title
            textSize = 15f
            setTextColor(Color.argb(232, 234, 240, 250))
            layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        }
        val valView = TextView(this).apply {
            text = initialVal
            textSize = 14.5f
            typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
        }
        row.addView(lbl)
        row.addView(valView)
        parent.addView(row)
        return valView
    }

    private fun makeGlassPillBtn(label: String, dp: Float, onClick: () -> Unit): TextView = TextView(this).apply {
        text = label
        gravity = Gravity.CENTER
        textSize = 14f
        typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
        setTextColor(Color.rgb(240, 246, 255))
        setPadding(0, (11f * dp).toInt(), 0, (11f * dp).toInt())
        background = pillBg(dp, Color.argb(200, 16, 22, 34), 22f)
        layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        setOnClickListener { onClick() }
    }

    private fun pillBg(dp: Float, color: Int, radiusDp: Float): GradientDrawable = GradientDrawable().apply {
        setColor(color)
        cornerRadius = radiusDp * dp
    }

    /** Full-bleed animated Linux Cairo ambient wash behind the settings sheet. */
    private class LiveCairoBackdropView(context: Context) : View(context) {
        private val cairoGlow = RosieCairoGlow()
        private var palette = "gemini"
        private var intensity = 1.15f
        private var active = true
        private var animTime = 0f
        private var lastMs = 0L

        fun setTheme(pal: String, glow: Float) {
            palette = pal
            intensity = glow
            invalidate()
        }

        fun setActive(a: Boolean) {
            active = a
            if (a) {
                lastMs = SystemClock.elapsedRealtime()
                postInvalidateOnAnimation()
            }
        }

        override fun onDraw(canvas: Canvas) {
            val w = width.toFloat()
            val h = height.toFloat()
            if (w <= 0f || h <= 0f) return

            val now = SystemClock.elapsedRealtime()
            val dt = if (lastMs > 0L) ((now - lastMs) / 1000f).coerceIn(0.001f, 0.033f) else 0.016f
            lastMs = now
            animTime += dt

            if (intensity > 0.01f) {
                val phase = animTime * 0.16f
                val ox = w * 0.5f
                val rx = min(w * 0.72f, 520f * resources.displayMetrics.density)
                val ry = min(h * 0.54f, 360f * resources.displayMetrics.density)

                // Top-edge flowing Cairo wash (identical to Linux Quick Settings!)
                cairoGlow.drawUnifiedWash(
                    canvas, palette, false,
                    ox, 0f, rx, ry,
                    phase, min(0.56f, 0.44f * intensity),
                )
                cairoGlow.drawUnifiedWash(
                    canvas, palette, false,
                    ox, 0f, rx * 0.68f, ry * 0.45f,
                    phase * 1.4f + 0.22f, min(0.68f, 0.54f * intensity),
                )
            }

            if (active && intensity > 0.01f) {
                postInvalidateOnAnimation()
            }
        }
    }

    /** Live miniature borderless Rosie pill showing the active palette's flowing gradient bars. */
    private class LivePillPreviewView(context: Context) : View(context) {
        private val dp = resources.displayMetrics.density
        private val rect = RectF()
        private val bgPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.argb(226, 10, 14, 21) }
        private val barPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            strokeCap = Paint.Cap.ROUND
            strokeWidth = 2.4f * dp
        }
        private val barCount = 22
        private val env = FloatArray(barCount) { i ->
            sin(Math.PI * i.toDouble() / (barCount - 1).toDouble()).toFloat().pow(0.45f)
        }
        private var palette = "gemini"
        private var cachedPal = ""
        private var cachedRev = -1
        private var cachedW = 0
        private var active = true
        private var animTime = 0f
        private var lastMs = 0L

        fun setTheme(pal: String) {
            palette = pal
            cachedPal = ""
            invalidate()
        }

        fun setActive(a: Boolean) {
            active = a
            if (a) {
                lastMs = SystemClock.elapsedRealtime()
                postInvalidateOnAnimation()
            }
        }

        override fun onDraw(canvas: Canvas) {
            val w = width.toFloat()
            val h = height.toFloat()
            if (w <= 0f || h <= 0f) return

            val rev = RosiePalettes.customRevision
            if (cachedPal != palette || cachedRev != rev || cachedW != width) {
                cachedPal = palette
                cachedRev = rev
                cachedW = width
                rect.set(0f, 0f, w, h)
                barPaint.shader = LinearGradient(
                    20f * dp, 0f, w - 20f * dp, h,
                    RosiePalettes.colors(palette), null, Shader.TileMode.CLAMP,
                )
            }

            val now = SystemClock.elapsedRealtime()
            val dt = if (lastMs > 0L) ((now - lastMs) / 1000f).coerceIn(0.001f, 0.033f) else 0.016f
            lastMs = now
            animTime += dt

            canvas.drawRoundRect(rect, h * 0.5f, h * 0.5f, bgPaint)

            val left = 26f * dp
            val right = w - 26f * dp
            val step = (right - left) / (barCount - 1).toFloat()
            val maxHalf = h * 0.30f
            val cy = h * 0.5f
            for (i in 0 until barCount) {
                val wave = 0.38f + 0.34f * sin(animTime * 3.1f + i * 0.42f) + 0.16f * sin(animTime * 5.3f - i * 0.7f)
                val halfH = max(2.2f * dp, wave.coerceIn(0.10f, 1f) * maxHalf * (0.45f + 0.55f * env[i]))
                val x = left + i * step
                canvas.drawLine(x, cy - halfH, x, cy + halfH, barPaint)
            }

            if (active) postInvalidateOnAnimation()
        }
    }

    /**
     * Borderless real-time 3-color Cairo spectrum editor:
     *  - Top: 3 soft glowing circular color stops (tap any stop to select)
     *  - Bottom: smooth rounded full-spectrum Hue bar (drag live to paint the Cairo glow!)
     */
    private class CustomThemeEditorView(context: Context) : View(context) {
        var onColorsChanged: ((Int, Int, Int, Boolean) -> Unit)? = null

        private val dp = resources.displayMetrics.density
        private val colors = intArrayOf(
            Color.rgb(61, 133, 255),
            Color.rgb(153, 92, 255),
            Color.rgb(20, 224, 214),
        )
        private var selectedIdx = 0
        private var draggingBar = false
        private val hsvTmp = FloatArray(3)

        private val barRect = RectF()
        private val swatchPaint = Paint(Paint.ANTI_ALIAS_FLAG)
        private val ringPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE
            strokeWidth = 2.0f * dp
            color = Color.argb(235, 248, 251, 255)
        }
        private val barPaint = Paint(Paint.ANTI_ALIAS_FLAG)
        private val thumbPaint = Paint(Paint.ANTI_ALIAS_FLAG)
        private var cachedBarW = 0

        fun setColors(c0: Int, c1: Int, c2: Int) {
            colors[0] = c0 or 0xFF000000.toInt()
            colors[1] = c1 or 0xFF000000.toInt()
            colors[2] = c2 or 0xFF000000.toInt()
            invalidate()
        }

        private fun swatchCenterX(i: Int, w: Float): Float {
            val spacing = 54f * dp
            return w * 0.5f + (i - 1) * spacing
        }

        private fun applyHueAtX(x: Float, commit: Boolean) {
            val u = ((x - barRect.left) / max(1f, barRect.width())).coerceIn(0f, 1f)
            hsvTmp[0] = u * 359.5f
            hsvTmp[1] = 0.84f
            hsvTmp[2] = 0.98f
            colors[selectedIdx] = Color.HSVToColor(hsvTmp)
            invalidate()
            onColorsChanged?.invoke(colors[0], colors[1], colors[2], commit)
        }

        override fun onTouchEvent(event: MotionEvent): Boolean {
            val x = event.x
            val y = event.y
            when (event.actionMasked) {
                MotionEvent.ACTION_DOWN -> {
                    parent?.requestDisallowInterceptTouchEvent(true)
                    if (y >= barRect.top - 14f * dp) {
                        draggingBar = true
                        applyHueAtX(x, commit = false)
                        return true
                    }
                    // Check 3 circular color swatches
                    val cy = 24f * dp
                    for (i in 0..2) {
                        val dx = x - swatchCenterX(i, width.toFloat())
                        val dy = y - cy
                        if (dx * dx + dy * dy <= (24f * dp) * (24f * dp)) {
                            selectedIdx = i
                            invalidate()
                            return true
                        }
                    }
                }
                MotionEvent.ACTION_MOVE -> {
                    if (draggingBar) {
                        applyHueAtX(x, commit = false)
                        return true
                    }
                }
                MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                    parent?.requestDisallowInterceptTouchEvent(false)
                    if (draggingBar) {
                        draggingBar = false
                        applyHueAtX(x, commit = true)
                        return true
                    }
                }
            }
            return super.onTouchEvent(event)
        }

        override fun onDraw(canvas: Canvas) {
            val w = width.toFloat()
            val h = height.toFloat()
            if (w <= 0f || h <= 0f) return

            val barH = 16f * dp
            val barPad = 14f * dp
            barRect.set(barPad, h - barH - 12f * dp, w - barPad, h - 12f * dp)

            if (cachedBarW != width) {
                cachedBarW = width
                val rainbow = IntArray(7) { i -> Color.HSVToColor(floatArrayOf(i * 60f, 0.84f, 0.98f)) }
                barPaint.shader = LinearGradient(
                    barRect.left, 0f, barRect.right, 0f,
                    rainbow, null, Shader.TileMode.CLAMP,
                )
            }

            // 1. Draw 3 glowing color stops
            val cy = 24f * dp
            for (i in 0..2) {
                val cx = swatchCenterX(i, w)
                val sel = (i == selectedIdx)
                val r = if (sel) 15f * dp else 12f * dp
                swatchPaint.color = Color.argb(if (sel) 70 else 36, Color.red(colors[i]), Color.green(colors[i]), Color.blue(colors[i]))
                canvas.drawCircle(cx, cy, r + 6f * dp, swatchPaint)
                swatchPaint.color = colors[i]
                canvas.drawCircle(cx, cy, r, swatchPaint)
                if (sel) {
                    canvas.drawCircle(cx, cy, r + 3f * dp, ringPaint)
                }
            }

            // 2. Smooth borderless Hue spectrum bar + glowing thumb
            canvas.drawRoundRect(barRect, barH * 0.5f, barH * 0.5f, barPaint)
            Color.colorToHSV(colors[selectedIdx], hsvTmp)
            val thumbX = barRect.left + (hsvTmp[0] / 360f).coerceIn(0f, 1f) * barRect.width()
            val thumbY = barRect.centerY()
            thumbPaint.color = Color.argb(235, 10, 14, 21)
            canvas.drawCircle(thumbX, thumbY, 11.5f * dp, thumbPaint)
            thumbPaint.color = colors[selectedIdx]
            canvas.drawCircle(thumbX, thumbY, 8.2f * dp, thumbPaint)
        }
    }
}
