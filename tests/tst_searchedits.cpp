// Searching a document that was changed without saving: every search uses the
// current text, and results in the list follow later edits.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/FindDialog.h"
#include "app/MainWindow.h"
#include "app/SearchController.h"
#include "app/SearchResultsPanel.h"
#include "core/SearchJob.h"
#include "editor/EditorView.h"

#include <QComboBox>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QTabWidget>
#include <QTreeWidget>
#include <QtTest>

using namespace wplus;

class TestSearchEdits : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    EditorView *view() const { return m_window->currentEditor(); }
    FindDialog *dialog() const { return m_window->search()->dialog(); }
    SearchResultsPanel *panel() const { return m_window->searchResults(); }
    void click(const char *button) const { dialog()->findChild<QPushButton *>(button)->click(); }
    QByteArray text() const { return view()->document()->read(0, view()->document()->size()); }
    // Runs "Find All" for `needle` and waits for the results.
    void findAll(const QString &needle)
    {
        m_window->search()->showFind();
        dialog()->setSearchText(needle);
        QSignalSpy finished(m_window->findChild<SearchJob *>(), &SearchJob::finished);
        click("findAll");
        QVERIFY(finished.wait(5000));
    }
    void activate(int index) { emit panel()->tree()->itemActivated(panelItem(index), 0); }
    QTreeWidgetItem *panelItem(int index) const
    {
        int seen = 0;
        QTreeWidget *tree = panel()->tree();
        for (int g = 0; g < tree->topLevelItemCount(); ++g) {
            for (int c = 0; c < tree->topLevelItem(g)->childCount(); ++c, ++seen) {
                if (seen == index)
                    return tree->topLevelItem(g)->child(c);
            }
        }
        return nullptr;
    }
    // The original file, then the user adds lines and text at the start and at the end without saving.
    QString openAndEdit()
    {
        const QString path = test::writeFile(*m_dir, "notes.txt", "first line\nthe needle is here\nlast line\n");
        m_window->openFiles({path});
        Document *document = view()->document();
        document->insert(0, "added at the start\nand one more line\n");
        document->insert(document->size(), "added at the end\nneedle number two\n");
        document->insert(document->lineStart(3), ">> "); // also text in front, on the line of the match
        return path;
    }

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        m_settings = std::make_unique<AppSettings>(
            std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = m_settings->values();
        values.restoreSession = false;
        m_settings->setValues(values);
        m_window = std::make_unique<MainWindow>(m_settings.get());
    }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    void findNextUsesTheCurrentText()
    {
        openAndEdit();
        view()->setSelection(0, 0);
        m_window->search()->showFind();
        dialog()->setSearchText("needle");
        click("findNext");
        const qint64 expected = text().indexOf("needle");
        QCOMPARE(view()->selectionStart(), expected); // not 15, its offset in the file
        QCOMPARE(view()->caretLine(), 3);
        click("findNext");
        QCOMPARE(view()->selectionStart(), text().indexOf("needle", expected + 1)); // the added one
    }

    void findAllUsesTheCurrentText()
    {
        openAndEdit();
        findAll("needle");
        QCOMPARE(panel()->resultCount(), 2);
        QCOMPARE(panel()->result(0).offset, text().indexOf("needle"));
        QCOMPARE(panel()->result(0).line, 3);
        activate(1);
        QCOMPARE(view()->selectionStart(), text().lastIndexOf("needle"));
    }

    void resultsFollowLaterEdits()
    {
        openAndEdit();
        findAll("needle");
        Document *document = view()->document();
        document->insert(0, "even more\nlines\n"); // after the search
        QCOMPARE(panel()->result(0).line, 5);
        QVERIFY(panelItem(0)->text(0).startsWith(QStringLiteral("Line 6:")));
        activate(0);
        QCOMPARE(view()->selectionStart(), text().indexOf("needle"));
        QCOMPARE(view()->selectedBytes(), QByteArray("needle"));

        // Text inserted right before the match moves it; inside the match makes it stale.
        const qint64 second = text().lastIndexOf("needle");
        document->insert(second, "a ");
        activate(1);
        QCOMPARE(view()->selectedBytes(), QByteArray("needle"));
        document->insert(text().lastIndexOf("needle") + 2, "X"); // "neXedle"
        QVERIFY(panel()->isStale(1));
        const qint64 caret = view()->caretPosition();
        activate(1); // does nothing
        QCOMPARE(view()->caretPosition(), caret);
        QVERIFY(!panel()->isStale(0));
    }

    void undoAndDeletingMoveResultsToo()
    {
        openAndEdit();
        findAll("needle");
        Document *document = view()->document();
        document->remove(0, document->lineStart(2)); // delete the two added lines at the start
        QCOMPARE(panel()->result(0).line, 1);
        activate(0);
        QCOMPARE(view()->selectedBytes(), QByteArray("needle"));
        document->undo();
        activate(0);
        QCOMPARE(view()->selectedBytes(), QByteArray("needle"));
        QCOMPARE(view()->caretLine(), 3);
    }

    void reloadAndCloseMakeResultsStale()
    {
        openAndEdit();
        findAll("needle");
        QVERIFY(view()->document()->reload());
        QVERIFY(panel()->isStale(0));
        QVERIFY(panel()->isStale(1));

        findAll("needle"); // a new search on the reloaded text
        QCOMPARE(panel()->resultCount(), 1);
        m_window->findChild<QTabWidget *>()->tabCloseRequested(0);
        QTRY_VERIFY(panel()->isStale(0)); // the document is deleted a moment later
    }

    void findInFilesUsesUnsavedChangesOfOpenFiles()
    {
        openAndEdit(); // notes.txt: open, changed, not saved
        test::writeFile(*m_dir, "other.txt", "a needle on disk\n");
        m_window->search()->showFindInFiles();
        dialog()->setSearchText("needle");
        dialog()->findChild<QComboBox *>("directory")->setCurrentText(m_dir->path());
        dialog()->findChild<QComboBox *>("filters")->setCurrentText("*.txt");
        QSignalSpy finished(m_window->findChild<SearchJob *>(), &SearchJob::finished);
        click("findInFiles");
        QVERIFY(finished.wait(5000));
        QCOMPARE(panel()->resultCount(), 3); // two in the edited notes.txt (one only exists unsaved), one in other.txt

        int notes = -1;
        for (int i = 0; i < panel()->resultCount(); ++i) {
            if (panel()->result(i).source.endsWith("notes.txt") && notes < 0)
                notes = i;
        }
        QVERIFY(notes >= 0);
        QCOMPARE(panel()->result(notes).line, 3);
        view()->document()->insert(0, "one more\n"); // and it follows edits like Find All
        activate(notes);
        QCOMPARE(view()->selectedBytes(), QByteArray("needle"));
        QCOMPARE(view()->caretLine(), 4);
    }
};

QTEST_MAIN(TestSearchEdits)
#include "tst_searchedits.moc"
