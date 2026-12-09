#pragma once

#include "core/wplus_core_export.h"

#include <QDir>
#include <QString>
#include <QStringList>

#include <functional>

namespace wplus {

// Visits `path` (a folder, or a file's folder) and then each folder above it, at most 64
// levels, until `visit` returns true. Returns the folder where it stopped, or an empty
// string. Shared by the project folder, the Git root and the .editorconfig lookup.
WPLUS_CORE_EXPORT QString walkUpwards(const QString &path, const std::function<bool(const QDir &folder)> &visit);

// What marks the top folder of a project. Names may contain * and ? ("*.sln").
// Strong markers (version control, IDE folders, solutions) decide on their own: the nearest
// folder with one is the project. Weak markers (build files) only count without a strong
// one; then the topmost folder of an unbroken chain of them wins, because CMakeLists.txt or
// package.json also lie in subfolders.
struct WPLUS_CORE_EXPORT ProjectMarkers
{
    QStringList strong;
    QStringList weak;

    static ProjectMarkers defaults();
    // From the preferences' lists ("a; b; *.c"); an empty list takes the default.
    static ProjectMarkers fromText(const QString &strong, const QString &weak);
    static QString defaultStrongText();
    static QString defaultWeakText();
};

struct ProjectRoot
{
    QString folder; // empty: no project
    QString marker; // the name that matched, e.g. ".git" or "CMakeLists.txt"
    bool strong = false;

    bool isValid() const { return !folder.isEmpty(); }
};

// The project that holds `path` (a file or a folder). The home folder and the folders above
// it are never a project of the files below them (~/.claude, ~/.vscode are settings there).
WPLUS_CORE_EXPORT ProjectRoot findProjectRoot(const QString &path, const ProjectMarkers &markers = ProjectMarkers::defaults());

// The folder of `path`: itself for a folder, else the folder of the file (also of a file
// that does not exist yet).
WPLUS_CORE_EXPORT QString folderOf(const QString &path);

// True if `folder` is `path` or one of the folders above it (case-insensitive on Windows).
WPLUS_CORE_EXPORT bool folderContains(const QString &folder, const QString &path);

} // namespace wplus
