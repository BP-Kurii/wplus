// Reformatting JSON and XML: only white space changes (strings, numbers, key
// order, comments stay); Edit -> Apply Formatting / Remove White Space with undo; compare
// tabs "Compare Formatted" (one value changed = one line) and "Ignore the Order of Keys".

#include "app/AppSettings.h"
#include "app/ComparePage.h"
#include "app/MainWindow.h"
#include "core/Document.h"
#include "core/Reformat.h"
#include "editor/EditorView.h"
#include "tst_reformat_data.h"

#include <QAction>
#include <QCheckBox>
#include <QFile>
#include <QMenu>
#include <QMenuBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QtTest>

#include <wplus/PluginApi.h>

using namespace wplus;

namespace {

QByteArray pretty(const QByteArray &json, bool sortKeys = false)
{
    Reformat::Options o;
    o.indent = "  ";
    o.sortKeys = sortKeys;
    const Reformat::Result r = Reformat::json(json, o);
    return r.ok ? r.text : "ERROR: " + r.error.toUtf8();
}

QByteArray compact(const QByteArray &json)
{
    Reformat::Options o;
    o.style = Reformat::Style::Compact;
    const Reformat::Result r = Reformat::json(json, o);
    return r.ok ? r.text : "ERROR: " + r.error.toUtf8();
}

QByteArray xml(const QByteArray &text, Reformat::Style style)
{
    Reformat::Options o;
    o.indent = "  ";
    o.style = style;
    const Reformat::Result r = Reformat::xml(text, o);
    return r.ok ? r.text : "ERROR: " + r.error.toUtf8();
}

} // namespace

class TestReformat : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    void createWindow()
    {
        m_settings = std::make_unique<AppSettings>(std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = m_settings->values();
        values.restoreSession = false;
        m_settings->setValues(values);
        m_window = std::make_unique<MainWindow>(m_settings.get());
        m_window->show();
        QVERIFY(QTest::qWaitForWindowExposed(m_window.get()));
    }
    QString write(const QString &name, const QByteArray &data)
    {
        QFile file(m_dir->filePath(name));
        if (file.open(QIODevice::WriteOnly))
            file.write(data);
        return file.fileName();
    }
    QAction *editAction(const char *name)
    {
        for (QMenu *menu : m_window->menuBar()->findChildren<QMenu *>())
            if (QAction *a = menu->findChild<QAction *>(QLatin1String(name)))
                return a;
        return m_window->findChild<QAction *>(QLatin1String(name));
    }

private slots:
    void init() { m_dir = std::make_unique<QTemporaryDir>(); }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    void jsonOnlyWhiteSpace()
    {
        const QByteArray minified = kData0;
        QCOMPARE(pretty(minified), QByteArray(kData1));
        QCOMPARE(compact(pretty(minified)), minified); // and back, byte for byte
        // Keys in order (for comparing).
        QCOMPARE(pretty(kData2, true).replace("\n", "").replace(" ", ""),
                 QByteArray(kData3));
        // Comments stay when indenting; on one line a // comment would hide the rest.
        const QByteArray withComments = "{\n  // a comment\n  \"a\": 1, /* b */ \"b\": 2\n}";
        QVERIFY(pretty(withComments).contains("// a comment\n"));
        QVERIFY(pretty(withComments).contains("/* b */"));
        QVERIFY(compact(withComments).startsWith("ERROR"));
        QCOMPARE(compact("{ /* b */ \"b\" : 2 }"), QByteArray("{/* b */\"b\":2}"));
        // Broken text is not touched.
        QVERIFY(pretty(kData4).startsWith("ERROR"));
        QVERIFY(pretty(kData5).startsWith("ERROR"));
        QVERIFY(pretty(kData6).startsWith("ERROR"));
        // CRLF documents get CRLF.
        Reformat::Options crlf;
        crlf.newline = "\r\n";
        QVERIFY(Reformat::json(kData7, crlf).text.contains("{\r\n"));
        QVERIFY(Reformat::supports("json") && Reformat::supports("xml"));
        QVERIFY(!Reformat::supports("yaml") && !Reformat::supports("html"));
    }

    void xmlOnlyWhiteSpace()
    {
        const QByteArray compactXml = kData8;
        const QByteArray indented = xml(compactXml, Reformat::Style::Pretty);
        QCOMPARE(indented, QByteArray(kData9));
        QCOMPARE(xml(indented, Reformat::Style::Compact), compactXml);
        QVERIFY(xml("<a><b></a>", Reformat::Style::Pretty).startsWith("ERROR"));
        QVERIFY(xml("<a", Reformat::Style::Pretty).startsWith("ERROR"));
        QVERIFY(xml("<!DOCTYPE x [<!ENTITY e \"v\">]><x/>", Reformat::Style::Pretty).startsWith("<!DOCTYPE x [<!ENTITY e \"v\">]>\n<x/>"));
    }

    void editMenu()
    {
        createWindow();
        m_window->openFiles({write("data.json", kData10)});
        QTRY_VERIFY(m_window->currentEditor() && m_window->currentEditor()->format());
        EditorView *view = m_window->currentEditor();
        Document *document = view->document();
        QAction *apply = editAction("applyFormatting");
        QAction *remove = editAction("removeWhitespace");
        QVERIFY(apply && remove);
        apply->trigger();
        QCOMPARE(document->read(0, document->size()).count('\n') >= 5, true);
        // The editor's tab width; the document's line ending (CRLF for a new file on Windows).
        QVERIFY(document->read(0, document->size()).replace("\r\n", "\n").startsWith("{\n    \"a\": 1,"));
        QCOMPARE(document->read(0, document->size()).contains("\r\n"), document->lineEnding() == Document::LineEnding::CRLF);
        remove->trigger();
        QCOMPARE(document->read(0, document->size()), QByteArray(kData11));
        document->undo(); // one step each
        QVERIFY(document->read(0, document->size()).contains("\n"));
        document->undo();
        QCOMPARE(document->read(0, document->size()), QByteArray(kData12));
        QVERIFY(!document->isModified());

        // Not for other formats; the menu disables it.
        m_window->openFiles({write("notes.yaml", "a: 1\n")});
        QTRY_VERIFY(m_window->currentEditor()->document()->filePath().endsWith("notes.yaml"));
        for (QMenu *menu : m_window->menuBar()->findChildren<QMenu *>())
            if (menu->actions().contains(apply))
                emit menu->aboutToShow();
        QVERIFY(!apply->isEnabled());
    }

    // decompiled C indented by its braces, long lines wrapped, comments untouched.
    void decompiledC()
    {
        Reformat::Options o;
        o.indent = "  ";
        o.width = 60;
        const auto format = [&](const QByteArray &text) {
            const Reformat::Result r = Reformat::pseudoC(text, o);
            return r.ok ? r.text : "ERROR: " + r.error.toUtf8();
        };
        // Pasted without indentation, with extra empty lines.
        QCOMPARE(format("undefined4 FUN_00401000(int param_1)\n"
                        "{\n"
                        "int iVar1;\n"
                        "\n\n\n"
                        "/* WARNING: Subroutine does not return */\n"
                        "if (param_1 == 0) {\n"
                        "iVar1 = 1;\n"
                        "}\n"
                        "else {\n"
                        "switch(param_1) {\n"
                        "case 1:\n"
                        "iVar1 = 2;\n"
                        "break;\n"
                        "default:\n"
                        "goto LAB_00401050;\n"
                        "}\n"
                        "}\n"
                        "LAB_00401050:\n"
                        "return iVar1; // \"{\" in a comment\n"
                        "}\n\n\n"),
                 QByteArray("undefined4 FUN_00401000(int param_1)\n"
                            "{\n"
                            "  int iVar1;\n"
                            "\n"
                            "  /* WARNING: Subroutine does not return */\n"
                            "  if (param_1 == 0) {\n"
                            "    iVar1 = 1;\n"
                            "  }\n"
                            "  else {\n"
                            "    switch(param_1) {\n"
                            "    case 1:\n"
                            "      iVar1 = 2;\n"
                            "      break;\n"
                            "    default:\n"
                            "      goto LAB_00401050;\n"
                            "    }\n"
                            "  }\n"
                            "LAB_00401050:\n"
                            "  return iVar1; // \"{\" in a comment\n"
                            "}\n"));
        // A long cast chain: broken after "=" and before the outermost operator, never inside a string.
        const QByteArray wrapped = format("void f(void)\n{\n"
                                          "uVar2 = *(undefined8 *)(*(longlong *)(param_1 + 0x10) + 8) + *(longlong *)(lVar3 + 0x28);\n"
                                          "puts(\"a very long string, with commas, that must stay on one line\");\n}\n");
        const QList<QByteArray> lines = wrapped.split('\n');
        QCOMPARE(lines[2], QByteArray("  uVar2 ="));
        QVERIFY(lines[3].startsWith("      *(undefined8 *)"));
        QVERIFY(lines[4].startsWith("      + *(longlong *)"));
        QCOMPARE(lines[5], QByteArray("  puts(\"a very long string, with commas, that must stay on one line\");"));
        for (const QByteArray &line : lines)
            QVERIFY2(line.size() <= 75, line.constData());
        // A comment over several lines keeps its own layout; CRLF stays CRLF.
        o.newline = "\r\n";
        QCOMPARE(format("void g(void)\r\n{\r\n/* first\r\n     second */\r\nx = 1;\r\n}"),
                 QByteArray("void g(void)\r\n{\r\n  /* first\r\n     second */\r\n  x = 1;\r\n}"));
        // Formatting twice changes nothing more.
        o.newline = "\n";
        QCOMPARE(format(wrapped), wrapped);
        // The samples of both tools: only white space changes, and a second pass changes nothing.
        o.width = 100;
        for (const char *name : {"ghidra-output.c", "ida-output.c"}) {
            QFile sample(QStringLiteral(WPLUS_TEST_ASSETS_DIR "/languages/") + QLatin1String(name));
            QVERIFY(sample.open(QIODevice::ReadOnly));
            const QByteArray original = sample.readAll();
            const QByteArray once = format(original);
            QVERIFY2(!once.startsWith("ERROR"), name);
            const auto visible = [](QByteArray text) {
                text.replace(' ', "").replace('\t', "").replace('\r', "").replace('\n', "");
                return text;
            };
            QCOMPARE(visible(once), visible(original));
            QCOMPARE(format(once), once);
        }
        // Only Pretty.
        o.style = Reformat::Style::Compact;
        QVERIFY(format("x;").startsWith("ERROR"));
        QVERIFY(Reformat::supports("pseudoc"));
        QVERIFY(!Reformat::supportsCompact("pseudoc"));
    }

    void compareFormatted()
    {
        createWindow();
        const QString left = write("left.json", kData13);
        const QString right = write("right.json", "{\n  \"id\": 1,\n  \"tags\": [\"a\", \"b\"],\n  \"name\": \"Bert\",\n  \"city\": \"Ulm\"\n}\n");
        m_window->openFiles({left, right});
        QTRY_COMPARE(m_window->findChild<QTabWidget *>()->count(), 2);
        auto *tabs = m_window->findChild<QTabWidget *>();
        tabs->setCurrentIndex(0);
        auto *menu = m_window->findChild<QMenu *>("compareWithMenu");
        emit menu->aboutToShow();
        menu->findChild<QAction *>("compareWithTab:1")->trigger();
        auto *page = qobject_cast<ComparePage *>(tabs->currentWidget());
        QVERIFY(page);
        QTRY_VERIFY(page->result());
        QVERIFY(page->canFormat());
        QVERIFY(page->result()->differenceCount() >= 1);
        Document *original = page->left()->document();

        page->setFormatted(true);
        QVERIFY(page->left()->document() != original); // an indented copy
        QVERIFY(page->left()->document()->isWriteProtected());
        QTRY_VERIFY(page->result() && !page->isComparing());
        // Line by line now: "tags" and "name" swapped places, the name differs.
        QVERIFY(page->result()->differenceCount() >= 1);
        QVERIFY(!page->copyToOtherSide(true)); // read-only copies

        page->setFormatted(true, true); // keys in order: only the name is left
        QTRY_VERIFY(page->result() && !page->isComparing());
        QCOMPARE(page->result()->differenceCount(), 1);
        QVERIFY(page->findChild<QCheckBox *>("compareSortKeys")->isChecked());

        page->setFormatted(false);
        QCOMPARE(page->left()->document(), original);
        QTRY_VERIFY(page->result() && !page->isComparing());
        // An edit of a document while formatted reaches the copy.
        page->setFormatted(true, true);
        original->replace(original->size() - 6, 5, "\"Ulm\"");
        original->insert(1, kData14);
        QTRY_VERIFY(page->left()->document()->read(0, 200).contains("\"added\": 2"));
    }
};

QTEST_MAIN(TestReformat)
#include "tst_reformat.moc"
