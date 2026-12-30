package dev.rosie.android.core

/**
 * Portable, UI-framework-agnostic navigation model for Rosie Mobile.
 *
 * Pure Kotlin (ZERO Android imports) so the exact same route graph, back-stack semantics,
 * and deep-navigation rules translate 1:1 to SwiftUI when building the iOS companion.
 */
enum class DesktopTab { LIVE_SCREEN, AGENT, LAPEL_MIC }

enum class MeetingTab { LIVE, VAULT, TASKS }

enum class ModelStudioTab { BINDINGS, MODELS, PROVIDERS }

enum class ComposerMode { CHAT, TASK }

enum class ThreadFilter { ALL, PINNED, INCOGNITO }

sealed class RosieRoute {
    data object ChatHome : RosieRoute()
    data object VoiceLive : RosieRoute()

    // Focused Workspace Screens (opened from Slide-Over Drawer)
    data class DesktopControl(val initialTab: DesktopTab = DesktopTab.LIVE_SCREEN) : RosieRoute()
    data class Meetings(val initialTab: MeetingTab = MeetingTab.LIVE) : RosieRoute()
    data class MeetingDetail(val meetingId: String) : RosieRoute()
    data object Workflows : RosieRoute()
    data object Vault : RosieRoute()
    data class VaultReader(val docKey: String) : RosieRoute()
    data object SmartHome : RosieRoute()
    data object SmartHomeBridges : RosieRoute()
    data object Profiles : RosieRoute()
    data class ProfileDetail(val profileName: String) : RosieRoute()

    // Progressive Settings Hub & Focused Sub-Screens (zero settings lost!)
    data object SettingsHub : RosieRoute()
    data object SettingsServer : RosieRoute()
    data class SettingsModelStudio(val initialTab: ModelStudioTab = ModelStudioTab.BINDINGS) : RosieRoute()
    data object SettingsAppearance : RosieRoute()
    data object SettingsVoice : RosieRoute()
    data object SettingsKeyboard : RosieRoute()
    data object SettingsPrivacy : RosieRoute()
}

/**
 * Immutable navigation stack reducer (Open/Closed & pure-functional).
 * Always keeps `RosieRoute.ChatHome` anchored at index 0.
 */
data class RosieNavStack(
    val entries: List<RosieRoute> = listOf(RosieRoute.ChatHome),
) {
    val current: RosieRoute get() = entries.lastOrNull() ?: RosieRoute.ChatHome
    val canPop: Boolean get() = entries.size > 1

    fun push(route: RosieRoute): RosieNavStack {
        if (current == route) return this
        if (route == RosieRoute.ChatHome) return RosieNavStack(listOf(RosieRoute.ChatHome))
        return RosieNavStack(entries + route)
    }

    /** Opens a top-level workspace cleanly directly above `ChatHome` (avoiding deep drawer stacks). */
    fun openWorkspace(route: RosieRoute): RosieNavStack {
        if (route == RosieRoute.ChatHome) return RosieNavStack(listOf(RosieRoute.ChatHome))
        return RosieNavStack(listOf(RosieRoute.ChatHome, route))
    }

    fun pop(): RosieNavStack {
        if (entries.size <= 1) return this
        return RosieNavStack(entries.dropLast(1))
    }

    fun popToRoot(): RosieNavStack = RosieNavStack(listOf(RosieRoute.ChatHome))
}
