#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/PreferencesDialog.h"
#include "editor/EditorView.h"

#include <QGroupBox>
#include <QLabel>
#include <QRadioButton>

#include <QSettings>
#include <QSignalSpy>
#include <QtTest>

using namespace wplus;

class TestAppSettings : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;
    int m_files = 0;
    QString m_path;

    std::unique_ptr<AppSettings> open() const
    {
        return std::make_unique<AppSettings>(std::make_unique<QSettings>(m_path, QSettings::IniFormat));
    }

private slots:
    void init() { m_path = m_dir.filePath(QStringLiteral("settings%1.ini").arg(m_files++)); }

    void defaultsWhenNothingIsStored()
    {
        QCOMPARE(open()->values(), AppSettingsValues());
    }

    void valuesSurviveARestart()
    {
        AppSettingsValues values;
        values.editor.wrapMode = WrapMode::PageWidth;
        values.editor.showMinimap = false;
        values.editor.tabWidth = 8;
        values.editor.fontFamily = QStringLiteral("Courier New");
        values.editor.pageWidthColumns = 100;
        values.zoomPercent = 150;
        values.iconTheme = QStringLiteral("tango");
        values.toolbarIconSize = 24;
        values.newDocumentLineEnding = Document::LineEnding::LF;
        values.editor.tabInserts = TabInserts::Spaces;
        values.editor.autoCompletion = false;
        values.editor.ghostText = false;
        values.editor.highlightBlock = false;
        values.editor.clickableLinks = false;
        values.editor.linkUrls = false;
        values.editor.caretBlinking = false;
        values.editor.caretWidth = 3;
        values.backupDelaySeconds = 10;
        values.rememberMarks = false;
        values.recentFilesCount = 5;
        values.rememberSearchOptions = false;
        values.searchMode = 2;
        values.searchMatchCase = true;
        values.searchWholeWord = true;
        values.searchWrapAround = false;
        values.searchSeed = AppSettingsValues::SearchSeed::SelectionOrWord;
        values.searchHistorySize = 7;
        values.searchSkipFolders = QStringLiteral("build*; .vs");
        values.searchMaxFileSizeMb = 64;
        values.showInspector = false;
        values.inspectorByteOrder = 2;
        values.editor.hex.startInOverwrite = false;
        values.print.marginLeft = 25;
        values.print.headerCenter = QStringLiteral("&F");
        values.print.colors = false;
        values.print.fontPointSize = 11.5;
        values.print.pdfPageSize = QStringLiteral("Letter");
        values.editor.hex.ownFont = true;
        values.editor.hex.fontFamily = QStringLiteral("Consolas");
        values.editor.hex.fontPointSize = 8;
        {
            auto settings = open();
            QSignalSpy spy(settings.get(), &AppSettings::changed);
            settings->setValues(values);
            QCOMPARE(spy.count(), 1);
        }
        QCOMPARE(open()->values(), values);
    }

    void generalValuesAreReadFromTheFile()
    {
        // Qt writes the group "general" as [%General] and reads it back only as "General":
        // with "general/..." keys the language and every other general setting fell back to
        // its default at each start (Linux, portable mode). Within one process the cache hid it,
        // so the file is written here as Qt leaves it on disk.
        {
            QFile file(m_path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("[%General]\nlanguage=de\nrestoreSession=false\nrecentFilesCount=4\n");
        }
        const AppSettingsValues values = open()->values();
        QCOMPARE(values.language, QStringLiteral("de"));
        QCOMPARE(values.restoreSession, false);
        QCOMPARE(values.recentFilesCount, 4);
    }

    void unchangedValuesDoNotNotify()
    {
        auto settings = open();
        QSignalSpy spy(settings.get(), &AppSettings::changed);
        settings->setValues(settings->values());
        QCOMPARE(spy.count(), 0);
    }

    void invalidStoredValuesFallBackOrAreClamped()
    {
        {
            QSettings raw(m_path, QSettings::IniFormat);
            raw.setValue(QStringLiteral("editor/tabWidth"), 99);
            raw.setValue(QStringLiteral("view/zoom"), 5000);
            raw.setValue(QStringLiteral("view/wrapMode"), QStringLiteral("sideways"));
            raw.setValue(QStringLiteral("toolbar/iconSize"), 17);
            raw.setValue(QStringLiteral("appearance/iconTheme"), QStringLiteral("unknown"));
            raw.setValue(QStringLiteral("view/caretWidth"), 40);
            raw.setValue(QStringLiteral("edit/tabInserts"), QStringLiteral("sideways"));
        }
        const auto settings = open();
        QCOMPARE(settings->values().editor.tabWidth, AppSettings::kMaxTabWidth);
        QCOMPARE(settings->values().zoomPercent, EditorView::kMaxZoom);
        QCOMPARE(settings->values().editor.wrapMode, WrapMode::Off);
        QCOMPARE(settings->values().toolbarIconSize, 16);
        QCOMPARE(settings->values().editor.caretWidth, 4);
        QCOMPARE(settings->values().editor.tabInserts, TabInserts::Tab);
        QCOMPARE(settings->values().iconTheme, QStringLiteral("fugue"));
    }

    // Offline mode: asked at the first start unless the administrator's
    // wplus-defaults.ini sets it; "locked" keeps the administrator's choice.
    void networkModeAndAdministratorDefaults()
    {
        {
            const auto settings = open();
            QVERIFY(!settings->values().offline);
            QVERIFY(!settings->values().networkAsked); // the first start asks
            QVERIFY(!settings->isNetworkLocked());
        }
        const QString admin = m_dir.filePath(QStringLiteral("wplus-defaults%1.ini").arg(m_files));
        const auto cleanUp = qScopeGuard([] { AppSettings::setAdminDefaultsFile({}); });
        AppSettings::setAdminDefaultsFile(admin);
        {
            QSettings file(admin, QSettings::IniFormat);
            file.setValue(QStringLiteral("network/offline"), true);
        }
        init(); // a new user
        {
            const auto settings = open();
            QVERIFY(settings->values().offline); // the administrator's default
            QVERIFY(settings->values().networkAsked); // no question
            QVERIFY(!settings->isNetworkLocked());
            AppSettingsValues values = settings->values();
            values.offline = false; // not locked: the user may go online
            settings->setValues(values);
        }
        QVERIFY(!open()->values().offline);

        {
            QSettings file(admin, QSettings::IniFormat);
            file.setValue(QStringLiteral("network/locked"), true);
        }
        const auto settings = open();
        QVERIFY(settings->isNetworkLocked());
        QVERIFY(settings->values().offline); // locked: the user's "online" no longer counts
        AppSettingsValues values = settings->values();
        values.offline = false;
        settings->setValues(values);
        QVERIFY(settings->values().offline);

        // Preferences > Network shows it, but it cannot be changed.
        PreferencesDialog dialog(settings.get());
        addDefaultPreferencesPages(dialog);
        auto *mode = dialog.findChild<QGroupBox *>(QStringLiteral("networkMode"));
        QVERIFY(mode && !mode->isEnabled());
        QVERIFY(dialog.findChild<QRadioButton *>(QStringLiteral("networkOffline"))->isChecked());
        QVERIFY(dialog.findChild<QLabel *>(QStringLiteral("networkLocked")));
    }

    void networkPage()
    {
        const auto settings = open();
        PreferencesDialog dialog(settings.get());
        addDefaultPreferencesPages(dialog);
        auto *mode = dialog.findChild<QGroupBox *>(QStringLiteral("networkMode"));
        QVERIFY(mode && mode->isEnabled());
        QVERIFY(!dialog.findChild<QLabel *>(QStringLiteral("networkLocked")));
        QVERIFY(dialog.findChild<QRadioButton *>(QStringLiteral("networkOnline"))->isChecked());
        dialog.findChild<QRadioButton *>(QStringLiteral("networkOffline"))->setChecked(true);
        dialog.apply();
        QVERIFY(settings->values().offline);
        QVERIFY(open()->values().offline); // saved
    }
};

QTEST_MAIN(TestAppSettings)
#include "tst_appsettings.moc"
