#pragma once

#include <QIcon>
#include <QPalette>

namespace wplus {

// Icons that stay readable on dark themes. The icon packs draw some icons as
// black or grey shapes only (bold, italic, underline, ...), which vanish on a dark
// background. Such a single-colored icon without enough contrast to the window color is
// drawn in the palette's text color; colored icons stay as they are.
QIcon readableIcon(const QIcon &icon, const QPalette &palette);
// QIcon::fromTheme(name) made readable for the palette.
QIcon themedIcon(const QString &name, const QPalette &palette);
// True if the icon would be recolored for this palette.
bool needsTint(const QIcon &icon, const QPalette &palette);
// The program icon (resources/app/wplus-<size>.png, made by tools/icons/make_app_icon.py).
// main() sets it for the whole application, so every window and dialog shows it.
QIcon applicationIcon();

} // namespace wplus
