#pragma once

#include "editor/EditorTheme.h"

#include <QList>
#include <QPalette>
#include <QString>

namespace wplus {

// Themes: the built-in ones ("system" follows the light or dark mode of the system,
// "light", "dark") and the user's own in <data>/themes/<file>.json:
//   {"name": "My theme", "base": "dark", "colors": {"background": "#101010", ...}}
// A user's theme names only the colors it changes; the rest comes from its base, which also
// decides whether the window is light or dark. Ids: "system", "light", "dark", "user:<file>".
namespace Themes {

struct Info
{
    QString id;
    QString name;    // shown (the user's own name; built-in ones are translated by the caller)
    bool builtIn = false;
};

struct Theme
{
    QString id;
    QString name;
    bool dark = false;  // the window is dark
    QString base;       // "light" or "dark"
    EditorTheme colors;
};

// The window's palette when the platform ignores a requested color scheme (Linux desktops such
// as COSMIC, the generic theme): dark, or the style's light standard palette.
QPalette windowPalette(bool dark);

QString folder(const QString &dataDirectory);
QList<Info> available(const QString &dataDirectory);
// The theme for an id; "system" becomes light or dark after `systemIsDark`; unknown ids: light.
Theme load(const QString &dataDirectory, const QString &id, bool systemIsDark);
// Writes a user's theme (a new file name from the name if `id` is empty); returns its id.
QString save(const QString &dataDirectory, const QString &id, const QString &name, const QString &base, const EditorTheme &colors);
bool remove(const QString &dataDirectory, const QString &id);
// Copies a theme file from elsewhere into the themes folder; returns its id ("" if not a theme).
QString import(const QString &dataDirectory, const QString &file);
bool exportTo(const QString &dataDirectory, const QString &id, const QString &file);

} // namespace Themes

} // namespace wplus
