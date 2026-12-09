// Notes in the window: adding and editing in the notes column, the notes files (user
// folder and .notes.wplus), reopening, a changed file, the hex view, the blue stripe.

#include "TestUtil.h"
#include "app/AppSettings.h"
#include "app/DocumentPage.h"
#include "app/MainWindow.h"
#include "app/NoteActions.h"
#include "app/NotesStore.h"
#include "core/Document.h"
#include "core/Notes.h"
#include "core/TextMarks.h"
#include "editor/EditorView.h"
#include "editor/HexView.h"
#include "editor/NotesColumn.h"

#include <QPlainTextEdit>
#include <QSettings>
#include <QtTest>

using namespace wplus;

class TestNotesStore : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<AppSettings> m_settings;
    std::unique_ptr<MainWindow> m_window;

    void createWindow(int storage = 0)
    {
        m_window.reset();
        m_settings = std::make_unique<AppSettings>(
            std::make_unique<QSettings>(m_dir->filePath("settings.ini"), QSettings::IniFormat));
        AppSettingsValues values = m_settings->values();
        values.notesStorage = storage;
        values.notesAuthor = QStringLiteral("tester (box)");
        values.restoreSession = false;
        m_settings->setValues(values);
        m_window = std::make_unique<MainWindow>(m_settings.get());
        m_window->resize(1100, 500);
        m_window->show();
        QVERIFY(QTest::qWaitForWindowExposed(m_window.get()));
    }
    EditorView *open(const QString &path)
    {
        m_window->openFiles({path});
        m_window->notesStore()->flush();
        return m_window->currentEditor();
    }
    QString write(const QString &name, const QByteArray &content)
    {
        QDir().mkpath(QFileInfo(m_dir->filePath(name)).absolutePath());
        return test::writeFile(*m_dir, name, content);
    }
    QString notesFolder() const { return m_dir->filePath("notes"); }
    // A note on [start, end) written in the column as the user would.
    QString writeNote(EditorView *view, qint64 start, qint64 end, const QString &text)
    {
        view->setSelection(start, end);
        const QString id = m_window->noteActions()->addNote();
        NotesColumn *column = view->notesColumn();
        if (!column->editor())
            return {};
        column->editor()->setPlainText(text);
        QTest::keyClick(column->editor(), Qt::Key_Return, Qt::ControlModifier);
        m_window->notesStore()->flush();
        return id;
    }

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_dir->isValid());
    }
    void cleanup()
    {
        m_window.reset();
        m_settings.reset();
        m_dir.reset();
    }

    void notesAreSavedAndComeBack()
    {
        createWindow();
        const QString path = write("work/a.txt", "alpha beta gamma\nsecond line\n");
        EditorView *view = open(path);
        QVERIFY(view);
        QVERIFY(!view->notesColumn()->isVisible());
        const QString id = writeNote(view, 6, 10, "Look at beta");
        QVERIFY(!id.isEmpty());
        QVERIFY(view->notesColumn()->isVisible());
        const TextNote *note = view->document()->marks()->note(id);
        QVERIFY(note);
        QCOMPARE(note->text, QStringLiteral("Look at beta"));
        QCOMPARE(note->author, QStringLiteral("tester (box)"));

        // Saved into the user's notes folder, with the file's hash; nothing beside the file.
        const QString file = userNotesFile(notesFolder(), path);
        QTRY_VERIFY(QFileInfo::exists(file));
        QVERIFY(!QFileInfo::exists(m_dir->filePath("work/.notes.wplus")));
        NotesFile read;
        QVERIFY(NotesFile::read(file, &read));
        QCOMPARE(read.files.size(), size_t(1));
        QCOMPARE(read.files[0].sha256, fileSha256(path));
        QCOMPARE(read.files[0].notes[0].anchor.selected, QByteArray("beta"));
        QCOMPARE(read.files[0].notes[0].anchor.line, 1);
        QCOMPARE(read.files[0].notes[0].anchor.column, 7);
        QCOMPARE(test::readFile(path), QByteArray("alpha beta gamma\nsecond line\n")); // the file itself untouched

        // Another window: the note is back, the file unchanged.
        createWindow();
        view = open(path);
        QTRY_COMPARE(view->document()->marks()->notes().size(), size_t(1));
        note = &view->document()->marks()->notes().front();
        QCOMPARE(note->start, 6);
        QCOMPARE(note->end, 10);
        QCOMPARE(note->place, TextNote::Place::Kept);
        QVERIFY(!view->document()->marks()->notesStatusIsWarning());
        QVERIFY(!view->document()->marks()->notesStatus().isEmpty());

        // Deleted: the user's notes file goes, it held nothing else.
        view->setSelection(7, 7);
        m_window->noteActions()->deleteNote();
        m_window->notesStore()->flush();
        QVERIFY(view->document()->marks()->notes().empty());
        QVERIFY(!QFileInfo::exists(file));
    }

    void aChangedFileIsNoticed()
    {
        createWindow();
        const QString path = write("b.txt", "one\ntwo three\nfour\n");
        EditorView *view = open(path);
        writeNote(view, 8, 13, "the three"); // "three"
        m_window.reset();

        write("b.txt", "zero\none\ntwo three\nfour\n"); // a line above
        createWindow();
        view = open(path);
        QTRY_COMPARE(view->document()->marks()->notes().size(), size_t(1));
        const TextNote &note = view->document()->marks()->notes().front();
        QCOMPARE(note.place, TextNote::Place::Found);
        QCOMPARE(view->document()->read(note.start, note.end - note.start), QByteArray("three"));
        QVERIFY(view->document()->marks()->notesStatusIsWarning());

        // Reloaded after another change: found again too.
        write("b.txt", "zero\none\nmore\ntwo three\nfour\n");
        QVERIFY(view->document()->reload());
        const TextNote &after = view->document()->marks()->notes().front();
        QCOMPARE(view->document()->read(after.start, after.end - after.start), QByteArray("three"));
    }

    void localNotesFileHoldsSeveralFiles()
    {
        createWindow(1);
        const QString a = write("proj/a.txt", "first file\n");
        const QString b = write("proj/sub/b.txt", "second file\n");
        writeNote(open(a), 0, 5, "note a");
        // b's folder has none: the nearest one above is used, not a new one beside b.
        writeNote(open(b), 0, 6, "note b");
        const QString local = m_dir->filePath("proj/.notes.wplus");
        QVERIFY(QFileInfo::exists(local));
        QVERIFY(!QFileInfo::exists(m_dir->filePath("proj/sub/.notes.wplus")));
        NotesFile read;
        QVERIFY(NotesFile::read(local, &read));
        QCOMPARE(read.files.size(), size_t(2));
        QVERIFY(read.find("a.txt"));
        QVERIFY(read.find("sub/b.txt"));
        QVERIFY(!QFileInfo::exists(notesFolder()));

        // A note from the local file stays there, even when the setting says otherwise now.
        AppSettingsValues values = m_settings->values();
        values.notesStorage = 0;
        m_settings->setValues(values);
        m_window.reset();
        createWindow(0);
        EditorView *view = open(a);
        QTRY_COMPARE(view->document()->marks()->notes().size(), size_t(1));
        view->document()->marks()->setNoteText(view->document()->marks()->notes().front().id, "changed a");
        m_window->notesStore()->flush();
        QVERIFY(NotesFile::read(local, &read));
        QCOMPARE(read.find("a.txt")->notes.front().text, QStringLiteral("changed a"));
        QVERIFY(!QFileInfo::exists(userNotesFile(notesFolder(), a)));
    }

    void escapeDropsANewNote()
    {
        createWindow();
        EditorView *view = open(write("c.txt", "text\n"));
        view->setSelection(0, 4);
        m_window->noteActions()->addNote();
        QVERIFY(view->notesColumn()->editor());
        QCOMPARE(view->document()->marks()->notes().size(), size_t(1));
        QTest::keyClick(view->notesColumn()->editor(), Qt::Key_Escape);
        QVERIFY(view->document()->marks()->notes().empty());
        QVERIFY(!view->notesColumn()->isVisible());
    }

    void hexViewHasTheColumnToo()
    {
        createWindow();
        EditorView *view = open(write("d.bin", QByteArray("\x01\x02\x03\x04 abc", 8)));
        DocumentPage *page = m_window->currentPage();
        page->setMode(DocumentPage::Mode::Hex);
        QVERIFY(page->hex());
        view->setSelection(1, 3);
        page->hex()->setFocus();
        const QString id = m_window->noteActions()->addNote();
        QVERIFY(page->hex()->notesColumn()->editor());
        page->hex()->notesColumn()->editor()->setPlainText("two bytes");
        QTest::keyClick(page->hex()->notesColumn()->editor(), Qt::Key_Return, Qt::ControlModifier);
        const TextNote *note = view->document()->marks()->note(id);
        QVERIFY(note);
        QCOMPARE(note->start, 1);
        QCOMPARE(note->end, 3);
        QVERIFY(page->hex()->notesColumn()->isVisible());

        // The column can be hidden; the notes stay.
        m_window->findChild<QAction *>("toggleNotesColumn")->trigger();
        QTRY_VERIFY(!page->hex()->notesColumn()->isVisible());
        QCOMPARE(view->document()->marks()->notes().size(), size_t(1));
    }

    void nextNoteSelectsIt()
    {
        createWindow();
        EditorView *view = open(write("e.txt", "aaa bbb ccc ddd\n"));
        writeNote(view, 4, 7, "b");
        writeNote(view, 12, 15, "d");
        view->setSelection(0, 0);
        m_window->noteActions()->gotoNote(true);
        QCOMPARE(view->selectionStart(), 4);
        m_window->noteActions()->gotoNote(true);
        QCOMPARE(view->selectionStart(), 12);
        m_window->noteActions()->gotoNote(false);
        QCOMPARE(view->selectionStart(), 4);
    }
};

QTEST_MAIN(TestNotesStore)
#include "tst_notesstore.moc"
