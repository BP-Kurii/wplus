// The INI format plugin: highlighting, detection, sections in the structure
// tree, the status bar path, Auto-Sign, key suggestions and value previews.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "editor/CompletionPopup.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"
#include "plugins/IniPlugin.h"

#include <QLabel>
#include <QSettings>
#include <QTabWidget>
#include <QToolButton>
#include <QtTest>

using namespace wplus;

namespace {

QString kinds(const QByteArray &line)
{
    std::vector<Token> tokens;
    std::unique_ptr<SyntaxHighlighter>(IniFormat().createHighlighter())->highlightLine(line, tokens);
    static const char *names[] = {"plain", "key", "string", "number", "bool", "null", "bracket", "punct",
                                  "comment", "section", "tag", "attr", "invalid"};
    QStringList list;
    for (const Token &token : tokens)
        list << QString::fromUtf8(line.mid(token.start, token.length)) + QLatin1Char('=') + QLatin1String(names[int(token.kind)]);
    return list.join(QLatin1Char(' '));
}

const QByteArray kServers = "[server1]\nhost = alpha\nport = 8080\ndebug = off\n\n"
                            "[server2]\nhost = beta\nport = 8081\ndebug = off\n\n"
                            "[server3]\n";

struct Editor
{
    Document document;
    IniFormat ini;
    std::unique_ptr<EditorView> view;

    explicit Editor(const QByteArray &text, qint64 caret)
    {
        document.insert(0, text);
        document.setLineEnding(Document::LineEnding::LF);
        view = std::make_unique<EditorView>(&document);
        EditorSettings settings;
        settings.autoFormat = false;
        view->setSettings(settings);
        view->setFormat(&ini);
        view->resize(600, 300);
        view->show();
        QTRY_VERIFY(view->structure()->tree() && !view->structure()->isPending());
        view->setFocus();
        view->setSelection(caret, caret);
    }
    QByteArray text() const { return document.read(0, document.size()); }
};

} // namespace

class TestIni : public QObject
{
    Q_OBJECT

private slots:
    void highlighting()
    {
        QCOMPARE(kinds("[database] ; main"), QStringLiteral("[=bracket database=section ]=bracket ; main=comment"));
        QCOMPARE(kinds("port = 5432"), QStringLiteral("port=key ==punct 5432=number"));
        QCOMPARE(kinds("  enabled: Yes"), QStringLiteral("enabled=key :=punct Yes=bool"));
        QCOMPARE(kinds("path = C:\\temp"), QStringLiteral("path=key ==punct C:\\temp=string"));
        QCOMPARE(kinds("# comment = not a key"), QStringLiteral("# comment = not a key=comment"));
        QCOMPARE(kinds("garbage"), QStringLiteral("garbage=invalid"));
    }

    void detection()
    {
        const IniFormat ini;
        QCOMPARE(ini.detect("a.ini", ""), 100);
        QCOMPARE(ini.detect(".editorconfig", ""), 100);
        QCOMPARE(ini.detect("app.conf", "; comment\n\n[server]\nport=1\n"), 70);
        QCOMPARE(ini.detect("app.conf", "port = 1\n"), 40);
        QCOMPARE(ini.detect("app.conf", "server {\n  listen 80;\n}"), 0);
        QCOMPARE(ini.detect("app.conf", "[1, 2, 3]"), 0); // JSON
        QCOMPARE(ini.detect("notes.txt", "[section]\n"), 0);
    }

    void sectionsAndPaths()
    {
        const QByteArray text = "global = 1\n[db]\nhost = h\n\n[web]\nport = 80\n";
        const std::atomic_bool cancelled = false;
        const StructureTree tree = IniFormat().analyze(text, cancelled);
        QVERIFY(tree.errors.empty());
        QCOMPARE(tree.nodes.size(), size_t(5));
        QCOMPARE(tree.nodes[1].kind, StructureNode::Kind::Section);
        QCOMPARE(tree.nodes[1].childCount, 1);
        QCOMPARE(text.mid(tree.nodes[1].start, tree.nodes[1].end - tree.nodes[1].start), QByteArray("[db]\nhost = h"));
        const auto read = [&](qint64 offset, qint64 length) { return text.mid(offset, length); };
        const IniFormat ini;
        QCOMPARE(ini.path(tree, 0, read), QStringLiteral("global"));
        QCOMPARE(ini.path(tree, 1, read), QStringLiteral("[db]"));
        QCOMPARE(ini.path(tree, 4, read), QStringLiteral("[web] › port"));
        QCOMPARE(DocumentStructure::computeFoldRegions(tree, text), (std::vector<FoldRegion>{{1, 2}, {4, 5}}));
    }

    void autoSign()
    {
        Editor editor("x = 1\n", 6);
        QTest::keyClicks(editor.view.get(), "[db");
        QCOMPARE(editor.text(), QByteArray("x = 1\n[db]"));
        QTest::keyClicks(editor.view.get(), "]");
        QCOMPARE(editor.view->caretPosition(), editor.document.size()); // stepped over
        QTest::keyClick(editor.view.get(), Qt::Key_Return);
        QTest::keyClicks(editor.view.get(), "name=");
        QVERIFY(editor.text().endsWith("name = "));
    }

    void keySuggestions()
    {
        Editor editor(kServers, kServers.size());
        QTest::keyClick(editor.view.get(), Qt::Key_Space, Qt::ControlModifier);
        QTRY_VERIFY(editor.view->isCompletionVisible());
        QCOMPARE(editor.view->completionPopup()->label(0), QStringLiteral("host"));
        QVERIFY(editor.view->completionPopup()->detail(0).startsWith(QStringLiteral("in 2 section"))); // plural by translation
        QTest::keyClicks(editor.view.get(), "po");
        QTRY_COMPARE(editor.view->completionPopup()->label(0), QStringLiteral("port"));
        QTest::keyClick(editor.view.get(), Qt::Key_Return);
        QVERIFY(editor.text().endsWith("[server3]\nport = "));
    }

    void valuePreview()
    {
        Editor editor(kServers + "port = ", kServers.size() + 7);
        QTest::keyClicks(editor.view.get(), "8");
        QTRY_COMPARE(editor.view->inlineSuggestion(), QStringLiteral("082")); // 8080, 8081 -> 8082
        QTest::keyClick(editor.view.get(), Qt::Key_Tab);
        QVERIFY(editor.text().endsWith("port = 8082"));
    }

    void windowShowsTheSectionPath()
    {
        QTemporaryDir dir;
        AppSettings settings(std::make_unique<QSettings>(dir.filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = settings.values();
        values.restoreSession = false;
        settings.setValues(values);
        MainWindow window(&settings);
        window.openFiles({test::writeFile(dir, "app.ini", "[database]\nhost = localhost\n")});
        auto *view = window.currentEditor();
        QCOMPARE(window.findChild<QLabel *>("formatLabel")->text(), QStringLiteral("INI"));
        QTRY_VERIFY(view->structure()->tree());
        view->setSelection(14, 14); // in "localhost"
        QCOMPARE(window.findChild<QToolButton *>("structurePath")->text(), QStringLiteral("[database] › host"));
    }
};

QTEST_MAIN(TestIni)
#include "tst_ini.moc"
