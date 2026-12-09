#pragma once

#include <QObject>

#include <functional>

namespace wplus::SystemColorScheme {

// The system's light or dark mode where Qt does not know it: on
// Linux desktops whose platform theme Qt lacks (COSMIC, the generic theme) Qt reports Unknown;
// then the freedesktop portal's "org.freedesktop.appearance color-scheme" is asked over D-Bus
// (an answer within 300 ms, else Unknown). Unknown on Windows/macOS, offscreen and without a portal.
Qt::ColorScheme portalScheme();

// Calls `changed` on `context`'s thread when the portal reports another color scheme
// (Linux only; does nothing elsewhere or without a session bus).
void watch(QObject *context, std::function<void()> changed);

} // namespace wplus::SystemColorScheme
