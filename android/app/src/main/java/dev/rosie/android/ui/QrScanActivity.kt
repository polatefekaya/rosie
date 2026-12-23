package dev.rosie.android.ui

import android.app.Activity
import android.content.Intent
import android.graphics.Color
import android.os.Bundle
import android.view.Gravity
import android.view.ViewGroup
import android.widget.FrameLayout
import android.widget.TextView
import androidx.appcompat.app.AppCompatActivity
import com.journeyapps.barcodescanner.BarcodeCallback
import com.journeyapps.barcodescanner.DecoratedBarcodeView

/**
 * Minimal offline QR scanner for `rosie://` desktop pairing cards (zero Google Play Services needed).
 */
class QrScanActivity : AppCompatActivity() {

    private lateinit var scanner: DecoratedBarcodeView
    private var handled = false

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val dp = resources.displayMetrics.density

        val root = FrameLayout(this).apply {
            setBackgroundColor(Color.BLACK)
        }

        scanner = DecoratedBarcodeView(this).apply {
            statusView?.visibility = android.view.View.GONE
            layoutParams = FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT,
            )
        }
        root.addView(scanner)

        val banner = TextView(this).apply {
            text = "Scan Rosie Desktop QR Code"
            setTextColor(Color.WHITE)
            textSize = 15f
            gravity = Gravity.CENTER
            setBackgroundColor(Color.argb(170, 9, 12, 18))
            setPadding((16f * dp).toInt(), (14f * dp).toInt(), (16f * dp).toInt(), (14f * dp).toInt())
            layoutParams = FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.TOP,
            )
        }
        root.addView(banner)
        setContentView(root)

        scanner.decodeContinuous(BarcodeCallback { res ->
            val raw = res.text ?: return@BarcodeCallback
            if (!handled && raw.trim().startsWith("rosie://", ignoreCase = true)) {
                handled = true
                setResult(Activity.RESULT_OK, Intent().putExtra(EXTRA_URI, raw))
                finish()
            }
        })
    }

    override fun onResume() {
        super.onResume()
        scanner.resume()
    }

    override fun onPause() {
        scanner.pause()
        super.onPause()
    }

    companion object {
        const val EXTRA_URI = "rosie_pair_uri"
    }
}
