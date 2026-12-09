// View > Outline: the structure of JSON, Markdown, INI and a programming language
// as a tree; a click jumps, the caret selects its item, the filter, tab switches.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/MainWindow.h"
#include "app/OutlinePanel.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"

#include <QAction>
#include <QLineEdit>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QtTest>

using namespace wplus;

class TestOutline : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    QAction *action(const char *name) const { return m_window->findChild<QAction *>(QLatin1String(name)); }
    OutlinePanel *panel() const { return m_window->findChild<OutlinePanel *>(); }
    EditorView *open(const char *name, const QByteArray &text)
    {
        m_window->openFiles({test::writeFile(*m_dir, name, text)});
        EditorView *view = m_window->currentEditor();
        view->structure()->analyzeNow();
        return view;
    }
    // "label" lines, indented by two spaces per level.
    QStringList shown() const
    {
        QStringList lines;
        for (QTreeWidgetItemIterator it(panel()->tree()); *it; ++it) {
            int depth = 0;
            for (QTreeWidgetItem *up = (*it)->parent(); up; up = up->parent())
                ++depth;
            lines << QString(depth * 2, QLatin1Char(' ')) + (*it)->text(0);
        }
        return lines;
    }
    QTreeWidgetItem *item(const QString &label) const
    {
        const QList<QTreeWidgetItem *> found = panel()->tree()->findItems(label, Qt::MatchExactly | Qt::MatchRecursive);
        return found.isEmpty() ? nullptr : found.first();
    }

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        m_settings = std::make_unique<AppSettings>(
            std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        m_window = std::make_unique<MainWindow>(m_settings.get());
    }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    void json()
    {
        EditorView *view = open("a.json", "{\n  \"name\": \"w+\",\n  \"users\": [\n    {\"id\": 1},\n    {\"id\": 2}\n  ]\n}\n");
        QVERIFY(!panel()); // made when first shown
        action("outline")->trigger();
        QVERIFY(panel());
        QTRY_VERIFY(item("users"));
        QCOMPARE(shown(), (QStringList{"{ }", "  name", "  users", "    [0]", "      id", "    [1]", "      id"}));
        QCOMPARE(item("users")->text(1), QStringLiteral("[2]"));
        // A click jumps to the key.
        emit panel()->tree()->itemClicked(item("users"), 0);
        QCOMPARE(view->caretPosition(), qint64(view->document()->read(0, view->document()->size()).indexOf("users")));
        // The caret selects its item.
        const qint64 second = view->document()->read(0, view->document()->size()).indexOf("2}");
        view->setSelection(second, second);
        QVERIFY(panel()->tree()->currentItem());
        QCOMPARE(panel()->tree()->currentItem()->text(0), QStringLiteral("id"));
        QCOMPARE(panel()->tree()->currentItem()->parent()->text(0), QStringLiteral("[1]"));
        // The filter keeps the matches and what leads to them.
        panel()->filterEdit()->setText("nam");
        QVERIFY(!item("name")->isHidden());
        QVERIFY(item("users")->isHidden());
        panel()->filterEdit()->clear();
        QVERIFY(!item("users")->isHidden());
    }

    void markdownAndIniAndTabs()
    {
        open("a.md", "# Title\n\ntext\n\n## First\n\nmore\n\n### Deep\n\n## Second\n");
        action("outline")->trigger();
        QTRY_VERIFY(item("Second"));
        QCOMPARE(shown(), (QStringList{"Title", "  First", "    Deep", "  Second"}));
        EditorView *ini = open("b.ini", "[general]\nkey=1\n[paths]\nhome=/x\n");
        QTRY_VERIFY(item("paths"));
        QCOMPARE(shown(), (QStringList{"general", "  key", "paths", "  home"}));
        QCOMPARE(panel()->view(), ini);
        // Closing the panel stops following.
        action("outline")->trigger();
        QVERIFY(!panel()->isVisible());
        QCOMPARE(panel()->view(), nullptr);
    }

    void programmingLanguageShowsFunctions()
    {
        open("a.py", "import os\n\nclass Shop:\n    def buy(self, item):\n        pass\n\ndef main():\n    pass\n");
        action("outline")->trigger();
        QTRY_VERIFY(!shown().isEmpty() && shown().first() != tr("No outline for this document"));
        const QStringList lines = shown();
        QVERIFY2(lines.join('|').contains("Shop"), qPrintable(lines.join('|')));
        QVERIFY2(lines.join('|').contains("main"), qPrintable(lines.join('|')));
    }

    void plainTextHasNoOutline()
    {
        open("a.txt", "just text\n");
        action("outline")->trigger();
        QCOMPARE(shown(), (QStringList{"No outline for this document"}));
    }
};

QTEST_MAIN(TestOutline)
#include "tst_outline.moc"
