#pragma once

#include <QString>
#include <QStringList>

class QLibrary;

namespace wplus {

// Loads a library that comes with w+ and is loaded only when needed (spell checking, the
// graphic view): next to the program (Windows), in lib/ of the build folder, or in
// ../lib when installed. Installed Linux libraries exist only under their versioned name
// (libwplus_x.so.1), so that is tried first. nullptr with `error` if none loads;
// the returned library is never unloaded by w+.
QLibrary *loadBundledLibrary(const QString &name, QString *error = nullptr, const QStringList &folders = {});

// The folders searched when `folders` is empty.
QStringList bundledLibraryFolders();

} // namespace wplus
