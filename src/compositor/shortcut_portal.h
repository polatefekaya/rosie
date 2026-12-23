/* XDG Desktop Portal GlobalShortcuts backend over GDBus (zero extra dependencies!).
 *
 * Works out of the box on GNOME 48+ (Ubuntu, Fedora Workstation), KDE Plasma 6
 * (Fedora KDE, CachyOS KDE), COSMIC, and Flatpak sandboxes.
 */
#ifndef ROSIE_SHORTCUT_PORTAL_H
#define ROSIE_SHORTCUT_PORTAL_H

#include "config.h"

#include <stdbool.h>

/* True if org.freedesktop.portal.GlobalShortcuts is reachable on the session D-Bus. */
bool rosie_shortcut_portal_available(void);

/* Open/refresh the portal GlobalShortcuts session and bind all `[shortcuts]` from `cfg`.
 * Incoming `Activated` signals execute each shortcut's CLI command asynchronously.
 */
bool rosie_shortcut_portal_start(const VoxConfig *cfg);

/* Close the portal session and unsubscribe D-Bus signals (safe no-op if inactive). */
void rosie_shortcut_portal_stop(void);

#endif /* ROSIE_SHORTCUT_PORTAL_H */
