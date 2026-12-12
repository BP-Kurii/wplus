// The text editor's context menu and the edit commands behind it: what it shows for a
// document, comments with the format's markers, case, Begin/End Select, Search on the Internet,
// the entries of a compare tab. The menu is filled, never shown (no visible windows in tests).

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/ComparePage.h"
#include "app/DocumentTabs.h"
#include "app/MainWindow.h"
#include "editor/EditorView.h"

#include <QAction>
#include <QClipboard>
#include <QGuiApplication>
#include <QLabel>
#include <QMenu>
#include <QToolButton>
#include <QTemporaryDir>
#include <QMessageBox>
#include <QTimer>
#include <QtTest>

using namespace wplus;

namespace {

// The object names of all entries, sub-menus included.
QStringList entries(const QMenu *menu)
{
    QStringList names;
    for (QAction *action : menu->actions()) {
        if (action->isSeparator())
            continue;
        if (action->menu())
            names += entries(action->menu());
        else if (!action->objectName().isEmpty())
            names << action->objectName();
    }
    return names;
}

} // namespace

class TestContextMenu : public QObject
{
    Q_OBJECT

private:
    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    EditorView *open(const char *name, const QByteArray &text)
    {
        m_window->openFiles({test::writeFile(*m_dir, name, text)});
        EditorView *view = m_window->currentEditor();
        view->setFocus();
        return view;
    }
    QStringList menuOf(EditorView *view)
    {
        QMenu menu;
        view->fillContextMenu(&menu, view->caretPosition());
        return entries(&menu);
    }
    QAction *action(const QString &name) const
    {
        for (QAction *found : m_window->findChildren<QAction *>(name)) {
            if (!found->menu())
                return found;
        }
        qFatal("action %s not found", qPrintable(name));
        return nullptr;
    }
    static QByteArray text(const EditorView *view) { return view->document()->read(0, view->document()->size()); }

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
        MainWindow::setUrlOpener({});
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    void basicEntriesAndComments()
    {
        EditorView *view = open("a.ini", "[section]\nkey=1\n");
        QTRY_VERIFY(view->format());
        const QStringList names = menuOf(view);
        for (const char *name : {"cut", "copy", "paste", "delete", "selectAll", "beginEndSelect", "beginEndSelectColumn", "upperCase",
                                 "lowerCase", "searchInternet", "toggleComment", "blockComment", "highlight:0",
                                 "highlightAll:0", "removeAllHighlights"})
            QVERIFY2(names.contains(QLatin1String(name)), name);
        QVERIFY(!names.contains("copyToLeft")); // only in compare tabs

        // INI comments with ";" (Ctrl+Q / Ctrl+/ toggles).
        view->selectAll();
        action("toggleComment")->trigger();
        QCOMPARE(text(view), QByteArray("; [section]\n; key=1\n"));
        action("toggleComment")->trigger();
        QCOMPARE(text(view), QByteArray("[section]\nkey=1\n"));
        view->undo();
        QCOMPARE(text(view), QByteArray("; [section]\n; key=1\n")); // one undo step each
    }

    void formatsWithoutComments()
    {
        EditorView *view = open("a.json", "{\"a\": 1}\n");
        QTRY_VERIFY(view->format());
        QVERIFY(!view->commentSyntax());
        QVERIFY(!menuOf(view).contains("toggleComment"));
        // Markdown has HTML comments.
        EditorView *markdown = open("a.md", "text\n");
        QTRY_VERIFY(markdown->format());
        QVERIFY(markdown->commentSyntax());
        markdown->setSelection(0, 0);
        action("toggleComment")->trigger();
        QCOMPARE(text(markdown), QByteArray("<!-- text -->\n"));
    }

    void convertCase()
    {
        EditorView *view = open("a.txt", "Grüße aus Köln\n");
        view->setSelection(0, 7); // "Grüße" in UTF-8
        action("upperCase")->trigger();
        QCOMPARE(text(view), QByteArray("GRÜSSE aus Köln\n"));
        view->selectAll();
        action("lowerCase")->trigger();
        QCOMPARE(text(view), QByteArray("grüsse aus köln\n"));
        // A selection with bytes that are not text in the encoding (0x81 is neither UTF-8 nor
        // Windows-1252) is left unchanged, so no byte is lost (the window says why).
        const QByteArray bytes("gr\xc3\xbc\xc3\x9f \x81 x", 10);
        EditorView *binary = open("b.txt", bytes);
        binary->selectAll();
        QVERIFY(!binary->convertCase(EditorView::TextCase::Upper));
        QCOMPARE(text(binary), bytes);
    }

    void deleteAndBeginEndSelect()
    {
        EditorView *view = open("a.txt", "0123456789");
        view->setSelection(2, 2);
        action("beginEndSelect")->trigger();
        QVERIFY(view->isMarkingSelection());
        view->setSelection(6, 6);
        action("beginEndSelect")->trigger();
        QVERIFY(!view->isMarkingSelection());
        QCOMPARE(view->selectionStart(), qint64(2));
        QCOMPARE(view->selectionEnd(), qint64(6));
        action("delete")->trigger();
        QCOMPARE(text(view), QByteArray("016789"));
    }

    // Edit > Line Operations.
    void lineOperations()
    {
        // Sorting follows the UI language; German here, so the result is the same everywhere.
        const QLocale before;
        QLocale::setDefault(QLocale(QLocale::German, QLocale::Germany));
        const auto restore = qScopeGuard([before] { QLocale::setDefault(before); });
        EditorView *view = open("lines.txt", "Datei10\nDatei2\näpfel\nZebra\nDatei2\n");
        view->setSelection(0, 0);
        // Without a selection over several lines: the whole document, in natural order.
        action("sortLinesAscending")->trigger();
        QCOMPARE(text(view), QByteArray("äpfel\nDatei2\nDatei2\nDatei10\nZebra\n"));
        action("removeDuplicateLines")->trigger();
        QCOMPARE(text(view), QByteArray("äpfel\nDatei2\nDatei10\nZebra\n"));
        view->undo();
        QCOMPARE(text(view), QByteArray("äpfel\nDatei2\nDatei2\nDatei10\nZebra\n"));
        view->undo(); // one step each
        QCOMPARE(text(view), QByteArray("Datei10\nDatei2\näpfel\nZebra\nDatei2\n"));

        view->setSelection(1, 1); // in "Datei10"
        action("moveLinesDown")->trigger();
        QCOMPARE(text(view), QByteArray("Datei2\nDatei10\näpfel\nZebra\nDatei2\n"));
        QCOMPARE(view->selectionStart(), qint64(8)); // the caret moved with its line
        action("duplicateLines")->trigger();
        QCOMPARE(text(view), QByteArray("Datei2\nDatei10\nDatei10\näpfel\nZebra\nDatei2\n"));
        QCOMPARE(action("moveLinesUp")->shortcut(), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Up));

        EditorView *spaces = open("spaces.txt", "a  \nb\t\nc\n");
        spaces->setSelection(0, 0);
        action("trimTrailingSpace")->trigger(); // nothing selected: the whole document
        QCOMPARE(text(spaces), QByteArray("a\nb\nc\n"));
        action("joinLines")->trigger();
        QCOMPARE(text(spaces), QByteArray("a b\nc\n"));
    }

    // line endings from the menu (also behind the status bar field), tabs and spaces.
    void lineEndingsAndTabs()
    {
        EditorView *view = open("eol.txt", "\ta\r\n\tb\n");
        auto *button = m_window->findChild<QToolButton *>(QStringLiteral("lineEndingButton"));
        QVERIFY(button && button->menu());
        QCOMPARE(button->text(), QStringLiteral("Mixed (Windows (CR LF))")); // CR LF and LF
        QMetaObject::invokeMethod(button->menu(), "aboutToShow"); // as when it opens
        QVERIFY(action("lineEndingsCrlf")->isChecked());
        action("lineEndingsLf")->trigger();
        QCOMPARE(text(view), QByteArray("\ta\n\tb\n"));
        QCOMPARE(button->text(), QStringLiteral("Unix (LF)"));
        QVERIFY(action("lineEndingsLf")->isChecked());
        // Classic Mac: LF in memory, the field and the menu say CR.
        action("lineEndingsCr")->trigger();
        QCOMPARE(text(view), QByteArray("\ta\n\tb\n"));
        QCOMPARE(button->text(), QStringLiteral("Macintosh (CR)"));
        QMetaObject::invokeMethod(button->menu(), "aboutToShow");
        QVERIFY(action("lineEndingsCr")->isChecked());
        view->undo();

        view->setSelection(0, 0);
        action("leadingTabsToSpaces")->trigger(); // nothing selected: the whole document
        const QByteArray spaces(view->settings().tabWidth, ' ');
        QCOMPARE(text(view), spaces + "a\n" + spaces + "b\n");
        action("leadingSpacesToTabs")->trigger();
        QCOMPARE(text(view), QByteArray("\ta\n\tb\n"));
        view->undo();
        view->undo();
        view->undo();
        QCOMPARE(text(view), QByteArray("\ta\r\n\tb\n"));
    }

    // .editorconfig on open and on save, detection, the status bar field.
    void indentation()
    {
        test::writeFile(*m_dir, ".editorconfig",
                        "root = true\n[*.json]\nindent_style = space\nindent_size = 2\n"
                        "trim_trailing_whitespace = true\ninsert_final_newline = true\n");
        EditorView *json = open("a.json", "{\n\t\"a\": 1  \n}");
        auto *button = m_window->findChild<QToolButton *>(QStringLiteral("indentButton"));
        QVERIFY(button && button->menu());
        QCOMPARE(button->text(), QStringLiteral("Spaces: 2")); // the .editorconfig beats the tab in the text
        QVERIFY(button->toolTip().contains(".editorconfig"));
        // Tab inserts its spaces, whatever the setting says.
        json->setSelection(2, 2);
        QTest::keyClick(json, Qt::Key_Tab);
        QCOMPARE(text(json).left(4), QByteArray("{\n  "));
        // Saving trims the line ends and adds the final line break, as one undo step.
        action("save")->trigger();
        QCOMPARE(text(json), QByteArray("{\n  \t\"a\": 1\n}\n"));
        QFile saved(m_dir->filePath("a.json"));
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(saved.readAll(), QByteArray("{\n  \t\"a\": 1\n}\n"));

        // Without an .editorconfig: detected from the text.
        EditorView *python = open("b.py", "def f():\n    return 1\n");
        QCOMPARE(button->text(), QStringLiteral("Spaces: 4"));
        QVERIFY(button->toolTip().contains("detected"));
        // The menu: tabs of width 2, then converting the indentation back to spaces.
        QMetaObject::invokeMethod(button->menu(), "aboutToShow");
        QVERIFY(button->menu()->findChild<QAction *>("indentSpaces")->isChecked());
        button->menu()->findChild<QAction *>("indentToTabs")->trigger();
        QCOMPARE(text(python), QByteArray("def f():\n\treturn 1\n"));
        QCOMPARE(button->text(), QStringLiteral("Tabs: 4"));
        QCOMPARE(python->tabWidth(), 4);
        QMetaObject::invokeMethod(button->menu(), "aboutToShow");
        button->menu()->findChild<QAction *>("indentWidth:2")->trigger();
        QCOMPARE(python->tabWidth(), 2);
        QMetaObject::invokeMethod(button->menu(), "aboutToShow");
        button->menu()->findChild<QAction *>("indentToSpaces")->trigger();
        QCOMPARE(text(python), QByteArray("def f():\n  return 1\n"));
        QCOMPARE(button->text(), QStringLiteral("Spaces: 2"));
        QMetaObject::invokeMethod(button->menu(), "aboutToShow");
        button->menu()->findChild<QAction *>("indentDetect")->trigger();
        QVERIFY(!python->hasFixedIndentation());
        QCOMPARE(button->text(), QStringLiteral("Spaces: 2")); // what the text now says
    }

    // the status bar shows how often the selected text occurs.
    void occurrenceCountInTheStatusBar()
    {
        EditorView *view = open("count.txt", "key: 1\nkey: 2\nmonkey\nkey\n");
        auto *label = m_window->findChild<QLabel *>(QStringLiteral("selectionLabel"));
        QVERIFY(label);
        view->setSelection(0, 3); // "key" as a whole word
        QTRY_VERIFY2(label->text().contains("| 3 match"), qPrintable(label->text())); // no translator in tests: "match(es)"
        view->setSelection(0, 0);
        QVERIFY(label->text().isEmpty());
    }

    // the same in column mode gives one cursor per line.
    void beginEndSelectInColumnMode()
    {
        EditorView *view = open("c.txt", "abcd\nefgh\nijkl\n");
        view->setSelection(1, 1);
        action("beginEndSelectColumn")->trigger();
        QVERIFY(view->isMarkingColumn());
        QVERIFY(action("beginEndSelectColumn")->isChecked());
        QVERIFY(!action("beginEndSelect")->isChecked());
        view->setSelection(13, 13);
        action("beginEndSelectColumn")->trigger();
        QVERIFY(!view->isMarkingSelection());
        QCOMPARE(view->cursorCount(), 3);
        view->copy();
        QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("bc\nfg\njk"));
        QCOMPARE(action("beginEndSelectColumn")->shortcut(), QKeySequence(Qt::ALT | Qt::SHIFT | Qt::Key_B));
    }

    // Opens the search address with the selection or the word at the cursor; never a browser in tests.
    void searchOnTheInternet()
    {
        QList<QUrl> opened;
        MainWindow::setUrlOpener([&opened](const QUrl &url) { opened << url; });
        EditorView *view = open("a.txt", "hello wide world\n");
        view->setSelection(6, 16);
        action("searchInternet")->trigger();
        QCOMPARE(opened.size(), 1);
        QCOMPARE(opened[0].toString(QUrl::FullyEncoded), QStringLiteral("https://duckduckgo.com/?q=wide%20world"));
        view->setSelection(1, 1); // in "hello"
        action("searchInternet")->trigger();
        QCOMPARE(opened.size(), 2);
        QVERIFY(opened[1].toString().endsWith(QStringLiteral("q=hello")));
    }

    // Links in a document: web pages at once, other schemes (ms-msdt:, search-ms:) only after a
    // question, anchors inside the document never leave it.
    void linkSchemes()
    {
        QList<QUrl> opened;
        MainWindow::setUrlOpener([&opened](const QUrl &url) { opened << url; });
        EditorView *view = open("links.md", "# Top\n\n[web](https://example.com) [odd](ms-msdt:/id x) [up](#top)\n");
        view->openLink(QStringLiteral("https://example.com"));
        QCOMPARE(opened.size(), 1);
        const auto answer = [&](QMessageBox::StandardButton button) {
            QTimer::singleShot(0, m_window.get(), [this, button] {
                if (auto *box = m_window->findChild<QMessageBox *>("unusualLinkQuestion"))
                    box->button(button)->click();
            });
        };
        answer(QMessageBox::Cancel);
        view->openLink(QStringLiteral("ms-msdt:/id x"));
        QCOMPARE(opened.size(), 1);
        answer(QMessageBox::Open);
        view->openLink(QStringLiteral("ms-msdt:/id x"));
        QCOMPARE(opened.size(), 2);
        QCOMPARE(opened[1].scheme(), QStringLiteral("ms-msdt"));
        view->setSelection(view->document()->size(), view->document()->size());
        view->openLink(QStringLiteral("#top"));
        QCOMPARE(opened.size(), 2);
        QCOMPARE(view->caretPosition(), qint64(0));
    }

    void compareTabsCanCopyDifferences()
    {
        m_window->openFiles({test::writeFile(*m_dir, "left.txt", "a\nb\n"), test::writeFile(*m_dir, "right.txt", "a\nc\n")});
        m_window->findChild<DocumentTabs *>()->setCurrentIndex(0);
        auto *compareWith = m_window->findChild<QMenu *>("compareWithMenu");
        emit compareWith->aboutToShow();
        compareWith->findChild<QAction *>("compareWithTab:1")->trigger();
        auto *page = qobject_cast<ComparePage *>(m_window->findChild<DocumentTabs *>()->currentWidget());
        QVERIFY(page);
        QVERIFY(QTest::qWaitFor([page] { return page->result() && !page->isComparing(); }, 10000));
        page->left()->setFocus();
        const QStringList names = menuOf(page->left());
        QVERIFY(names.contains("copyToRight"));
        QVERIFY(names.contains("copyToLeft"));
        QVERIFY(names.contains("cut"));
    }
};

QTEST_MAIN(TestContextMenu)
#include "tst_contextmenu.moc"
