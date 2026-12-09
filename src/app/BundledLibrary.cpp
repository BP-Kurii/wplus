#include "BundledLibrary.h"

#include "wplus_version.h"

#include <QCoreApplication>
#include <QLibrary>

namespace wplus {

QStringList bundledLibraryFolders()
{
    const QString dir = QCoreApplication::applicationDirPath();
    return {dir, dir + QStringLiteral("/lib"), dir + QStringLiteral("/../" WPLUS_LIBDIR)};
}

QLibrary *loadBundledLibrary(const QString &name, QString *error, const QStringList &folders)
{
    auto *library = new QLibrary;
    QStringList errors;
    for (const QString &folder : folders.isEmpty() ? bundledLibraryFolders() : folders) {
        const QString path = folder + QLatin1Char('/') + name;
#ifndef Q_OS_WIN
        library->setFileNameAndVersion(path, WPLUS_VERSION_MAJOR); // lib<name>.so.1 (installed)
        if (library->load())
            return library;
#endif
        library->setFileName(path); // <name>.dll, lib<name>.so (build folder)
        if (library->load())
            return library;
        errors << library->errorString();
    }
    if (error)
        *error = errors.join(QStringLiteral("; "));
    delete library;
    return nullptr;
}

} // namespace wplus
