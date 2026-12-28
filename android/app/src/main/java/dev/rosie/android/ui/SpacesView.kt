package dev.rosie.android.ui

import android.content.Context
import android.view.ViewGroup
import android.widget.FrameLayout
import android.widget.LinearLayout
import dev.rosie.android.design.RosieSegmentedBar
import dev.rosie.android.mascot.MascotAudioFrame

/**
 * Unified borderless `Spaces` workspace:
 * Clean hairline segmented switcher (`Vault` · `Smart Home` · `Profiles`) with zero card clutter.
 */
class SpacesView(
    context: Context,
    private val hub: RosieSessionHub,
    hasMicPermission: () -> Boolean,
    requestMicPermission: () -> Unit,
    onAskInChat: (String) -> Unit,
) : LinearLayout(context) {

    private val segBar: RosieSegmentedBar
    val vaultView: VaultCompanionView
    val homeProfilesView: SmartHomeProfilesView

    private var activeSegment: Int = 0

    init {
        orientation = LinearLayout.VERTICAL
        layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)

        segBar = RosieSegmentedBar(context, listOf("Vault", "Smart Home", "Profiles")) { idx ->
            switchSegment(idx)
        }
        addView(segBar)

        val body = FrameLayout(context).apply {
            layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f)
        }
        vaultView = VaultCompanionView(context, hub, onAskInChat)
        homeProfilesView = SmartHomeProfilesView(context, hub, hasMicPermission, requestMicPermission).apply {
            visibility = GONE
        }
        body.addView(vaultView)
        body.addView(homeProfilesView)
        addView(body)

        refreshTheme()
    }

    private fun switchSegment(idx: Int) {
        activeSegment = idx
        when (idx) {
            0 -> {
                vaultView.visibility = VISIBLE
                homeProfilesView.visibility = GONE
                vaultView.render()
            }
            1 -> {
                vaultView.visibility = GONE
                homeProfilesView.visibility = VISIBLE
                homeProfilesView.setMode(SmartHomeProfilesView.Mode.SMART_HOME)
            }
            else -> {
                vaultView.visibility = GONE
                homeProfilesView.visibility = VISIBLE
                homeProfilesView.setMode(SmartHomeProfilesView.Mode.PROFILES)
            }
        }
    }

    fun feedAudio(frame: MascotAudioFrame) {
        homeProfilesView.feedAudio(frame)
    }

    fun refreshTheme() {
        segBar.setAccentColor(RosiePalettes.accentColor(hub.cfg.palette))
        vaultView.refreshTheme()
        homeProfilesView.refreshTheme()
    }

    fun render() {
        vaultView.render()
        homeProfilesView.render()
    }
}
