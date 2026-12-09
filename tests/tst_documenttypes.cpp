// Settings per document type in the window, and the large-file mode in
// the editor.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "core/Document.h"
#include "editor/DocumentStructure.h"
#include "editor/FormatRegistry.h"
#include "editor/EditorView.h"
#include "editor/OccurrenceCounter.h"

#include <QAction>
#include <QTemporaryDir>
#include <QtTest>

using namespace wplus;

class TestDocumentTypes : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    QAction *action(const char *name) const { return m_window->findChild<QAction *>(QLatin1String(name)); }
    EditorView *open(const char *name, const QByteArray &text)
    {
        m_window->openFiles({test::writeFile(*m_dir, name, text)});
        return m_window->currentEditor();
    }

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        m_settings = std::make_unique<AppSettings>(
            std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = m_settings->values();
        values.documentTypes.insert("json", QVariantMap{{"wrapMode", "page"}, {"tabWidth", 2}, {"showWhitespace", true}});
        m_settings->setValues(values);
        m_window = std::make_unique<MainWindow>(m_settings.get());
    }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    void eachTypeGetsItsSettings()
    {
        EditorView *json = open("a.json", "{}\n");
        EditorView *text = open("a.txt", "text\n");
        QCOMPARE(json->settings().wrapMode, WrapMode::PageWidth);
        QCOMPARE(json->tabWidth(), 2);
        QVERIFY(json->settings().showWhitespace);
        QCOMPARE(text->settings().wrapMode, m_settings->values().editor.wrapMode);
        QCOMPARE(text->tabWidth(), m_settings->values().editor.tabWidth);
        // Changing the general settings keeps the type's own ones.
        AppSettingsValues values = m_settings->values();
        values.editor.tabWidth = 8;
        values.editor.autoSign = false;
        m_settings->setValues(values);
        QCOMPARE(json->tabWidth(), 2);
        QVERIFY(!json->settings().autoSign); // not changed by the type: the general one
        QCOMPARE(text->tabWidth(), 8);
    }

    // The View menu shows what applies to the current document; it changes the type's own
    // setting where the type has one, else the general one.
    void viewMenuFollowsTheType()
    {
        open("a.json", "{}\n");
        QVERIFY(action("toggleWhitespace")->isChecked()); // the JSON type's
        QVERIFY(action("wrapPageWidth")->isChecked());
        EditorView *text = open("a.txt", "text\n");
        QVERIFY(!action("toggleWhitespace")->isChecked()); // the general one
        action("toggleWhitespace")->trigger(); // plain text has no own value: the general one changes
        QVERIFY(m_settings->values().editor.showWhitespace);
        QVERIFY(text->settings().showWhitespace);
        m_window->openFiles({m_dir->filePath("a.json")});
        QVERIFY(action("toggleWhitespace")->isChecked());
        action("toggleWhitespace")->trigger(); // JSON's own value changes
        QCOMPARE(m_settings->values().documentTypes.value("json").value("showWhitespace").toBool(), false);
        QVERIFY(m_settings->values().editor.showWhitespace); // the general one stays
    }

    // Another format (Language menu, Save As) brings that type's settings.
    void settingsFollowTheFormat()
    {
        EditorView *view = open("b.txt", "{\"a\": 1}\n");
        QCOMPARE(view->tabWidth(), m_settings->values().editor.tabWidth);
        QVERIFY(view->document()->saveAs(m_dir->filePath("b.json")));
        QTRY_COMPARE(view->tabWidth(), 2);
    }

    // above the limit the structure, spelling and counting are left out (as chosen).
    void largeFileMode()
    {
        Document document;
        QByteArray json = "[";
        while (json.size() < 4000)
            json += "{\"key\": 1},\n";
        json += "{}]\n";
        document.insert(0, json);
        EditorView view(&document);
        EditorSettings settings;
        settings.largeFile.limitBytes = 1000; // the document is "large"
        view.setSettings(settings);
        QVERIFY(view.isLargeFile());
        DocumentStructure *structure = view.structure();
        FormatPlugin *format = m_window->formats()->formatFor("a.json", json);
        QVERIFY(format);
        view.setFormat(format);
        structure->analyzeNow();
        QTest::qWait(DocumentStructure::kDelayMs + 100);
        QVERIFY(!structure->tree()); // no structure in large files
        view.setSelection(3, 6); // "key"
        QCOMPARE(view.occurrences()->needle(), QByteArray()); // not counted

        settings.largeFile.noStructure = false;
        settings.largeFile.noOccurrences = false;
        view.setSettings(settings);
        QTRY_VERIFY(structure->tree());
        view.setSelection(3, 6);
        QCOMPARE(view.occurrences()->needle(), QByteArray("key"));
        QTRY_VERIFY(view.occurrences()->result().count > 1);

        settings.largeFile.limitBytes = 0; // never large
        view.setSettings(settings);
        QVERIFY(!view.isLargeFile());
    }
};

QTEST_MAIN(TestDocumentTypes)
#include "tst_documenttypes.moc"
