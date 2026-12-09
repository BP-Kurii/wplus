// Libraries loaded when needed (spelling, graphic view) are found where an
// installation puts them: on Linux only under their versioned name (the graphic
// view and the spell checker did not load in ~/wplus).
#include "app/BundledLibrary.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QLibrary>
#include <QTemporaryDir>
#include <QTest>

using namespace wplus;

class BundledLibraryTest : public QObject
{
    Q_OBJECT

private slots:
    void loadsFromTheBuildFolder()
    {
        QString error;
        QLibrary *library = loadBundledLibrary(QStringLiteral("wplus_spelling"), &error);
        QVERIFY2(library, qPrintable(error));
        QVERIFY(library->resolve("wplus_create_spell_service"));
    }

    void loadsTheVersionedNameOfAnInstallation()
    {
#ifdef Q_OS_WIN
        QSKIP("Windows DLLs have no versioned names");
#else
        // An installation's lib folder: only libwplus_spelling.so.1, no libwplus_spelling.so.
        const QString built = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("lib/libwplus_spelling.so"));
        QVERIFY2(QFile::exists(built), qPrintable(built));
        QTemporaryDir installed;
        QVERIFY(QFile::copy(QFileInfo(built).canonicalFilePath(), installed.filePath(QStringLiteral("libwplus_spelling.so.1"))));
        QString error;
        QLibrary *library = loadBundledLibrary(QStringLiteral("wplus_spelling"), &error, {installed.path()});
        QVERIFY2(library, qPrintable(error));
        QCOMPARE(QFileInfo(library->fileName()).absolutePath(), QFileInfo(installed.path()).absoluteFilePath());
#endif
    }

    void saysWhyNothingLoaded()
    {
        QTemporaryDir empty;
        QString error;
        QVERIFY(!loadBundledLibrary(QStringLiteral("wplus_nothing"), &error, {empty.path()}));
        QVERIFY(!error.isEmpty());
    }
};

QTEST_GUILESS_MAIN(BundledLibraryTest)
#include "tst_bundledlibrary.moc"
