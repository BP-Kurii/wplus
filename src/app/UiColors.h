#pragma once

#include <QColor>
#include <QLabel>
#include <QPalette>
#include <QString>
#include <QWidget>

namespace wplus {

// Colors of texts in dialogs that must stay readable in light and dark themes
// (hard-coded dark colors vanish on a dark background).
inline bool isDarkPalette(const QPalette &palette)
{
    return palette.color(QPalette::WindowText).lightnessF() > palette.color(QPalette::Window).lightnessF();
}

inline QColor errorTextColor(const QPalette &palette)
{
    return isDarkPalette(palette) ? QColor(0xFF, 0x80, 0x76) : QColor(0xC6, 0x28, 0x28);
}

inline QColor successTextColor(const QPalette &palette)
{
    return isDarkPalette(palette) ? QColor(0x7E, 0xD3, 0x82) : QColor(0x1E, 0x7B, 0x1E);
}

// "color: ...;" for a label showing problems.
inline QString errorStyle(const QWidget *widget)
{
    return QStringLiteral("color: %1;").arg(errorTextColor(widget->palette()).name());
}

// A dimmed explanation: the theme's placeholder color, which is readable in both themes
// (unlike "mid", which is nearly black in a dark Windows theme).
inline void makeNote(QLabel *label)
{
    label->setForegroundRole(QPalette::PlaceholderText);
}

} // namespace wplus
