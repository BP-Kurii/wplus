#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/FindDialog.h"
#include "app/MainWindow.h"
#include "app/SearchController.h"
#include "app/SearchResultsPanel.h"
#include "core/Document.h"
#include "core/TextMarks.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QRadioButton>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QTreeWidget>
#include <QMessageBox>
#include <QTimer>
#include <QApplication>
#include <QtTest>

using namespace wplus;

class TestFindDialog : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;
    int m_files = 0;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    FindDialog *dialog() const { return m_window->search()->dialog(); }
    EditorView *view() const { return m_window->findChild<EditorView *>(); }
    QByteArray contents() const { return view()->document()->read(0, view()->document()->size()); }
    QString status() const { return dialog()->findChild<QLabel *>("status")->text(); }
    void click(const char *button) const { dialog()->findChild<QPushButton *>(button)->click(); }

    void open(const QByteArray &content, const char *extension = "txt")
    {
        m_window->openFiles({test::writeFile(m_dir, QStringLiteral("f%1.%2").arg(m_files++).arg(QLatin1String(extension)), content)});
    }
    QByteArray selected() const
    {
        return view()->document()->read(view()->selectionStart(), view()->selectionEnd() - view()->selectionStart());
    }

private slots:
    void init()
    {
        const QString path = m_dir.filePath(QStringLiteral("settings%1.ini").arg(m_files++));
        m_settings = std::make_unique<AppSettings>(std::make_unique<QSettings>(path, QSettings::IniFormat));
        m_window = std::make_unique<MainWindow>(m_settings.get());
    }
    void cleanup() { m_window.reset(); }

    // Preferences > Search: fixed start options, and the word at the cursor as search text.
    void optionsAndSearchTextFromThePreferences()
    {
        open("alpha beta gamma");
        view()->setSelection(7, 7); // inside "beta"
        AppSettingsValues values = m_settings->values();
        values.searchSeed = AppSettingsValues::SearchSeed::SelectionOrWord;
        values.rememberSearchOptions = false;
        values.searchMatchCase = true;
        values.searchMode = int(SearchQuery::Mode::Regex);
        m_settings->setValues(values);
        m_window->search()->showFind();
        QCOMPARE(dialog()->findChild<QComboBox *>("findText")->currentText(), QStringLiteral("beta"));
        QVERIFY(dialog()->query().matchCase);
        QCOMPARE(dialog()->query().mode, SearchQuery::Mode::Regex);
        dialog()->hide();
        // Without a selection and with "selection only": the field keeps what was searched last.
        values.searchSeed = AppSettingsValues::SearchSeed::Selection;
        values.rememberSearchOptions = true;
        m_settings->setValues(values);
        view()->setSelection(1, 1);
        m_window->search()->showFind();
        QCOMPARE(dialog()->findChild<QComboBox *>("findText")->currentText(), QStringLiteral("beta"));
    }

    void usualWindowsShortcuts()
    {
        const auto shortcut = [this](const char *name) {
            return m_window->findChild<QAction *>(QString::fromLatin1(name))->shortcut();
        };
        QCOMPARE(shortcut("find"), QKeySequence(Qt::CTRL | Qt::Key_F));
        QCOMPARE(shortcut("findNext"), QKeySequence(Qt::Key_F3));
        QCOMPARE(shortcut("findPrevious"), QKeySequence(Qt::SHIFT | Qt::Key_F3));
        QCOMPARE(shortcut("replace"), QKeySequence(Qt::CTRL | Qt::Key_H));
        QCOMPARE(shortcut("findInFiles"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F));
    }

    void dialogShowsTheFindIcon()
    {
        m_window->search()->showFind();
        QVERIFY(!dialog()->windowIcon().isNull());
        QCOMPARE(dialog()->windowIcon().cacheKey(), QIcon::fromTheme(QStringLiteral("edit-find")).cacheKey());
    }

    void heightFollowsTheTab()
    {
        m_window->search()->showFind();
        const int findHeight = dialog()->height();
        m_window->search()->showReplace();
        QVERIFY(dialog()->height() > findHeight);
        m_window->search()->showFindInFiles();
        QVERIFY(dialog()->height() > findHeight);
        m_window->search()->showFind(); // back: shrinks again
        QCOMPARE(dialog()->height(), findHeight);

        dialog()->resize(dialog()->width() + 200, dialog()->height());
        const int widened = dialog()->width();
        m_window->search()->showReplace();
        QCOMPARE(dialog()->width(), widened); // a width set by the user is kept
    }

    void findNextSelectsMatchesAndWraps()
    {
        open("alpha beta alpha");
        m_window->search()->showFind();
        dialog()->setSearchText("alpha");
        click("findNext");
        QCOMPARE(view()->selectionStart(), 0);
        QCOMPARE(view()->selectionEnd(), 5);
        click("findNext");
        QCOMPARE(view()->selectionStart(), 11);
        click("findNext"); // wraps around
        QCOMPARE(view()->selectionStart(), 0);
        QVERIFY(!status().isEmpty());
        click("findPrevious");
        QCOMPARE(view()->selectionStart(), 11);
    }

    void notFoundAndInvalidPatternsAreReported()
    {
        open("text");
        m_window->search()->showFind();
        dialog()->setSearchText("missing");
        click("findNext");
        QVERIFY(status().contains("missing"));
        dialog()->setMode(SearchQuery::Mode::Regex);
        dialog()->setSearchText("(broken");
        click("findNext");
        QVERIFY(status().contains("regular expression"));
    }

    void replaceReplacesTheSelectedMatchAndMovesOn()
    {
        open("a1 a2 a3");
        m_window->search()->showReplace();
        dialog()->setMode(SearchQuery::Mode::Regex);
        dialog()->setSearchText("a(\\d)");
        dialog()->setReplaceText("b$1");
        click("replace"); // selects the first match
        QCOMPARE(view()->selectionStart(), 0);
        click("replace"); // replaces it, selects the next one
        QCOMPARE(contents(), QByteArray("b1 a2 a3"));
        QCOMPARE(view()->selectionStart(), 3);
    }

    void replaceAllIsOneUndoStep()
    {
        open("x-x-x\nx");
        m_window->search()->showReplace();
        dialog()->setMode(SearchQuery::Mode::Extended);
        dialog()->setSearchText("x");
        dialog()->setReplaceText("\\t");
        click("replaceAll");
        QCOMPARE(contents(), QByteArray("\t-\t-\t\n\t"));
        QVERIFY(status().contains('4'));
        view()->undo();
        QCOMPARE(contents(), QByteArray("x-x-x\nx"));
    }

    // For plugins (API 1.40): find and count without the dialog; the count goes to
    // the status bar.
    void findAndCountTextForPlugins()
    {
        open("Error one\nno error here\nErrors and Error\n");
        m_window->search()->findText(QStringLiteral("Error"), true, true);
        QCOMPARE(selected(), QByteArray("Error"));
        QCOMPARE(view()->selectionStart(), 0);
        m_window->search()->findNext(true); // F3 continues with it
        QCOMPARE(view()->selectionStart(), qint64(QByteArray("Error one\nno error here\nErrors and ").size()));
        QVERIFY(dialog()->isHidden());
        QSignalSpy message(m_window->search(), &SearchController::statusMessage);
        m_window->search()->countText(QStringLiteral("error"), false, true);
        QVERIFY(message.wait(5000));
        QVERIFY2(message.first().first().toString().startsWith('3'), qPrintable(message.first().first().toString()));
        // A count from the dialog itself stays in the dialog.
        click("count");
        QVERIFY(!message.wait(500));
    }

    void countAndFindAllInDocument()
    {
        open("one\ntwo one\nthree one");
        m_window->search()->showFind();
        dialog()->setSearchText("one");
        QSignalSpy finished(m_window->findChild<SearchJob *>(), &SearchJob::finished);
        click("count");
        QVERIFY(finished.wait(5000));
        QVERIFY(status().contains('3'));

        click("findAll");
        QVERIFY(finished.wait(5000));
        QCOMPARE(m_window->searchResults()->resultCount(), 3);
        QVERIFY(!m_window->searchResults()->isHidden()); // the window itself is not shown in tests

        // Activating a result selects it in the editor.
        QTreeWidgetItem *second = m_window->searchResults()->tree()->topLevelItem(0)->child(1);
        emit m_window->searchResults()->tree()->itemActivated(second, 0);
        QCOMPARE(view()->selectionStart(), 8);
        QCOMPARE(view()->caretLine(), 1);
    }

    // Structure paths: Find Next/Previous, Count, Find All and Bookmark Lines with a
    // JSONPath on the structure tree; replacing is not offered.
    void structurePaths()
    {
        open("{\"users\": [\n  {\"name\": \"Anna\", \"age\": 34},\n  {\"name\": \"Bert\", \"age\": 27},\n"
             "  {\"name\": \"Cem\", \"age\": 51}\n]}\n",
             "json");
        view()->structure()->analyzeNow();
        QTRY_VERIFY(view()->structure()->tree() && !view()->structure()->isPending());
        m_window->search()->showFind();
        dialog()->setMode(SearchQuery::Mode::Structure);
        QVERIFY(!dialog()->findChild<QPushButton *>("replaceAll")->isEnabled());
        QVERIFY(!dialog()->findChild<QWidget *>("matchCase")->isEnabled());
        dialog()->setSearchText("$.users[*].name");
        view()->setSelection(0, 0);
        click("findNext");
        QTRY_COMPARE(selected(), QByteArray("\"Anna\""));
        QVERIFY(status().contains('3'));
        click("findNext"); // from the cache now
        QCOMPARE(selected(), QByteArray("\"Bert\""));
        click("findPrevious");
        QCOMPARE(selected(), QByteArray("\"Anna\""));
        click("findPrevious"); // wraps around
        QCOMPARE(selected(), QByteArray("\"Cem\""));

        QSignalSpy finished(m_window->findChild<SearchJob *>(), &SearchJob::finished);
        dialog()->setSearchText("$.users[?(@.age > 30)].name");
        click("count");
        QVERIFY(finished.wait(5000));
        QVERIFY(status().contains('2'));
        click("findAll");
        QVERIFY(finished.wait(5000));
        QCOMPARE(m_window->searchResults()->resultCount(), 2);
        QTreeWidgetItem *second = m_window->searchResults()->tree()->topLevelItem(0)->child(1);
        emit m_window->searchResults()->tree()->itemActivated(second, 0);
        QCOMPARE(selected(), QByteArray("\"Cem\""));
        QCOMPARE(view()->caretLine(), 3);
        click("bookmarkAll");
        QVERIFY(finished.wait(5000));
        QCOMPARE(view()->document()->marks()->bookmarks().size(), size_t(2));

        // Edited text: the search waits for the new tree.
        view()->document()->insert(view()->document()->size() - 3, ",\n  {\"name\": \"Dora\", \"age\": 61}");
        dialog()->setSearchText("$.users[-1].name");
        click("findNext");
        QTRY_COMPARE(selected(), QByteArray("\"Dora\""));

        // Errors are reported.
        dialog()->setSearchText("users.name");
        click("findNext");
        QVERIFY(status().contains("$"));
        dialog()->setSearchText("$.nobody");
        click("findNext");
        QTRY_VERIFY(status().contains("$.nobody"));
        click("replaceAll"); // disabled, and refused anyway
        QVERIFY(status().contains("$.nobody"));
    }

    // In structure-path mode Find starts with the path at the cursor; the status bar's path
    // can be searched with too. Plain text has no structure.
    void structurePathFromTheCursor()
    {
        open("<list><item id=\"1\">a</item><item id=\"2\">b</item></list>\n", "xml");
        view()->structure()->analyzeNow();
        QTRY_VERIFY(view()->structure()->tree() && !view()->structure()->isPending());
        view()->setSelection(30, 30); // inside the second item
        dialog()->setMode(SearchQuery::Mode::Structure);
        m_window->search()->showFind();
        const QString path = dialog()->findChild<QComboBox *>("findText")->currentText();
        QCOMPARE(path, view()->structure()->pathAt(30));
        QVERIFY(path.startsWith("/list/item"));
        click("findNext");
        QTRY_VERIFY(view()->hasSelection());
        QVERIFY(selected().startsWith("<item id=\"2\""));
        dialog()->hide();
        m_window->search()->showStructureQuery("//item/@id");
        QCOMPARE(dialog()->query().mode, SearchQuery::Mode::Structure);
        QCOMPARE(dialog()->query().pattern, QStringLiteral("//item/@id"));

        open("just text\n");
        dialog()->setSearchText("$.a");
        click("findNext");
        QVERIFY(status().contains("structure"));
    }

    void findInFilesListsMatchesAndOpensThem()
    {
        QTemporaryDir root;
        const QString a = test::writeFile(root, "a.txt", "needle\nhay");
        test::writeFile(root, "b.txt", "hay\nhay needle");
        m_window->search()->showFindInFiles();
        dialog()->setSearchText("needle");
        dialog()->findChild<QComboBox *>("directory")->setCurrentText(root.path());
        dialog()->findChild<QComboBox *>("filters")->setCurrentText("*.txt");
        QSignalSpy finished(m_window->findChild<SearchJob *>(), &SearchJob::finished);
        click("findInFiles");
        QVERIFY(finished.wait(5000));
        QCOMPARE(m_window->searchResults()->resultCount(), 2);

        QTreeWidget *tree = m_window->searchResults()->tree();
        QTreeWidgetItem *result = nullptr;
        for (int i = 0; i < tree->topLevelItemCount() && !result; ++i) {
            if (tree->topLevelItem(i)->text(0).contains("b.txt"))
                result = tree->topLevelItem(i)->child(0);
        }
        QVERIFY(result);
        emit tree->itemActivated(result, 0);
        QVERIFY(view()->document()->filePath().endsWith("b.txt"));
        QCOMPARE(view()->selectionStart(), 8);
    }

    // Replace in Files: open documents change in w+ (undo possible), other files on disk with
    // their encoding and line endings; the question first.
    void replaceInFilesChangesOpenAndClosedFiles()
    {
        QTemporaryDir root;
        const QString openFile = test::writeFile(root, "open.txt", "needle one\nneedle two\n");
        const QString closedFile = test::writeFile(root, "closed.txt", "a needle\r\nb needle\r\n");
        const QString utf16 = test::writeFile(root, "wide.txt", QByteArray("\xFF\xFE", 2) + QByteArray("n\0e\0e\0d\0l\0e\0", 12));
        test::writeFile(root, "other.md", "needle stays (filter)");
        m_window->openFiles({openFile});
        m_window->search()->showFindInFiles();
        dialog()->setSearchText("needle");
        dialog()->setReplaceText("pin");
        dialog()->findChild<QComboBox *>("directory")->setCurrentText(root.path());
        dialog()->findChild<QComboBox *>("filters")->setCurrentText("*.txt");
        QTimer::singleShot(0, this, [] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            QVERIFY(box);
            box->button(QMessageBox::Yes)->click();
        });
        QSignalSpy finished(m_window->findChild<SearchJob *>(), &SearchJob::finished);
        click("replaceInFiles");
        QVERIFY(finished.wait(5000));
        QTRY_VERIFY(status().contains("replaced"));
        QVERIFY(status().contains(QLocale().toString(5))); // 2 + 2 + 1
        // The open document: changed, not saved, one undo step.
        EditorView *opened = view();
        QCOMPARE(opened->document()->read(0, 100), QByteArray("pin one\npin two\n"));
        QVERIFY(opened->document()->isModified());
        QCOMPARE(test::readFile(openFile), QByteArray("needle one\nneedle two\n"));
        opened->undo();
        QCOMPARE(opened->document()->read(0, 100), QByteArray("needle one\nneedle two\n"));
        // The others on disk, byte for byte in their format.
        QCOMPARE(test::readFile(closedFile), QByteArray("a pin\r\nb pin\r\n"));
        QCOMPARE(test::readFile(utf16), QByteArray("\xFF\xFE", 2) + QByteArray("p\0i\0n\0", 6));
        QCOMPARE(test::readFile(root.filePath("other.md")), QByteArray("needle stays (filter)"));
    }

    // Ctrl+F3: the word at the cursor (or the selection) is searched at once.
    void findSelectedTextSearchesTheWord()
    {
        open("alpha beta\ngamma beta\nbeta");
        view()->setSelection(7, 7); // in the first "beta"
        m_window->findChild<QAction *>("findSelectedNext")->trigger();
        QCOMPARE(view()->selectionStart(), 17);
        QCOMPARE(view()->selectionEnd(), 21);
        QCOMPARE(dialog()->query().pattern, QStringLiteral("beta"));
        m_window->findChild<QAction *>("findSelectedPrevious")->trigger();
        QCOMPARE(view()->selectionStart(), 6);
        QCOMPARE(m_window->findChild<QAction *>("findSelectedNext")->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_F3));
    }

    // A byte pattern looks for binary files: "Skip binary files" does not apply.
    void findInFilesWithBytePatterns()
    {
        QTemporaryDir root;
        test::writeFile(root, "tool.exe", QByteArray::fromHex("4D5A000048 8BC4 E8 10203040 00"));
        test::writeFile(root, "notes.txt", "no bytes like that");
        m_window->search()->showFindInFiles();
        dialog()->findChild<QRadioButton *>("modeHex")->setChecked(true);
        QVERIFY(!dialog()->findChild<QCheckBox *>("skipBinary")->isEnabled());
        QVERIFY(dialog()->findChild<QCheckBox *>("skipBinary")->isChecked()); // kept for the text modes
        QVERIFY(!dialog()->fileOptions().skipBinaryFiles);
        dialog()->setSearchText("48 8B ? E8");
        dialog()->findChild<QComboBox *>("directory")->setCurrentText(root.path());
        dialog()->findChild<QComboBox *>("filters")->setCurrentText("*.*");
        QSignalSpy finished(m_window->findChild<SearchJob *>(), &SearchJob::finished);
        click("findInFiles");
        QVERIFY(finished.wait(5000));
        QCOMPARE(m_window->searchResults()->resultCount(), 1);
        dialog()->findChild<QRadioButton *>("modeNormal")->setChecked(true);
        QVERIFY(dialog()->findChild<QCheckBox *>("skipBinary")->isEnabled());
        QVERIFY(dialog()->fileOptions().skipBinaryFiles);
    }
};

QTEST_MAIN(TestFindDialog)
#include "tst_finddialog.moc"
