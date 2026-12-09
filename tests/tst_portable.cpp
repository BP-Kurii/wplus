// Portable mode: a folder "data" next to the program holds the settings and all of
// w+'s data; plugins get that folder from the host (plugin API 1.25).

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "cli/SingleInstance.h"
#include "editor/FormatRegistry.h"

#include <QCoreApplication>
#include <QDir>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

using namespace wplus;

class TestPortable : public QObject
{
    Q_OBJECT

private slots:
    void dataFolderOfTheSettings()
    {
        QTemporaryDir dir;
        QSettings ini(dir.filePath("settings.ini"), QSettings::IniFormat);
        QCOMPARE(AppSettings::dataDirectoryFor(ini), QFileInfo(dir.path()).absoluteFilePath());
        QSettings native(QStringLiteral("wplus-tests"), QStringLiteral("portable"));
        QCOMPARE(AppSettings::dataDirectoryFor(native), QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
    }

    // Only a "data" folder next to the program makes w+ portable.
    void portableWhenTheFolderExists()
    {
        const QString folder = QCoreApplication::applicationDirPath() + "/data";
        if (QFileInfo::exists(folder))
            QSKIP("a data folder already lies next to the test programs");
        QVERIFY(AppSettings::portableSettingsFile().isEmpty());
        QVERIFY(QDir().mkdir(folder));
        const QString file = AppSettings::portableSettingsFile();
        QDir(folder).removeRecursively();
        QCOMPARE(file, folder + "/settings.ini");
    }

    // Portable copies (and different data folders) are separate single instances.
    void instancesPerDataFolder()
    {
        QCOMPARE(SingleInstance::defaultName("C:/Tools/wplus/data"), SingleInstance::defaultName("c:/tools/wplus/data/"));
        QVERIFY(SingleInstance::defaultName("C:/Tools/wplus/data") != SingleInstance::defaultName("D:/wplus/data"));
    }

    // The plugins' own folders (here: language descriptions) are in the data folder.
    void pluginsReadTheDataFolder()
    {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("languages"));
        test::writeFile(dir, "languages/portable-test.json",
                        "{\"id\": \"portabletest\", \"name\": \"Portable Test\", \"extensions\": [\"ptest\"], "
                        "\"lineComments\": [{\"start\": \"#\"}], \"words\": {\"keyword\": [\"SAY\"]}}");
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        QCOMPARE(settings.dataDirectory(), QFileInfo(dir.path()).absoluteFilePath());
        MainWindow window(&settings);
        bool found = false;
        for (FormatPlugin *format : window.formats()->formats())
            found = found || format->formatId() == QLatin1String("portabletest");
        QVERIFY(found);
    }
};

QTEST_MAIN(TestPortable)
#include "tst_portable.moc"
