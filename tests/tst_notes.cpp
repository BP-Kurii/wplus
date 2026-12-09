// Notes: places that follow edits, the notes file, and finding a note again in a
// changed file.

#include "TestUtil.h"
#include "core/Document.h"
#include "core/Notes.h"
#include "core/TextMarks.h"

#include <QSignalSpy>
#include <QtTest>

using namespace wplus;

class TestNotes : public QObject
{
    Q_OBJECT

    static std::unique_ptr<Document> document(const QByteArray &text)
    {
        auto document = std::make_unique<Document>();
        document->insert(0, text);
        document->breakUndoGroup();
        return document;
    }

    static TextNote note(qint64 start, qint64 end, const QString &text = QStringLiteral("n"))
    {
        TextNote n;
        n.start = start;
        n.end = end;
        n.text = text;
        return n;
    }

private slots:
    void notesFollowEdits()
    {
        auto doc = document("alpha beta gamma\n");
        TextMarks *marks = doc->marks();
        QSignalSpy changed(marks, &TextMarks::notesChanged);
        QSignalSpy moved(marks, &TextMarks::notesMoved);
        const QString beta = marks->addNote(note(6, 10, "about beta")); // "beta"
        const QString point = marks->addNote(note(11, 11, "before gamma"));
        QCOMPARE(changed.count(), 2);
        QVERIFY(changed[0][0].toBool());
        QVERIFY(!beta.isEmpty() && beta != point);
        QVERIFY(marks->note(beta)->created.isValid());

        doc->insert(0, "AA "); // before both
        QCOMPARE(marks->note(beta)->start, 9);
        QCOMPARE(marks->note(beta)->end, 13);
        QCOMPARE(marks->note(point)->start, 14);
        QVERIFY(moved.count() >= 1);
        QCOMPARE(changed.count(), 2); // moving is no change to save

        doc->insert(9, "x"); // typed at the start of "beta": stays with "beta"
        QCOMPARE(marks->note(beta)->start, 10);
        doc->insert(14, "y"); // typed right after "beta": stays outside
        QCOMPARE(marks->note(beta)->end, 14);
        doc->insert(16, "z"); // typed at the point note: it stays before "gamma"
        QCOMPARE(marks->note(point)->start, 17);

        doc->remove(5, 20); // its text removed: the note stays, as a point
        QCOMPARE(marks->notes().size(), size_t(2));
        QCOMPARE(marks->note(beta)->start, marks->note(beta)->end);

        QVERIFY(marks->setNoteText(beta, "changed"));
        QCOMPARE(marks->note(beta)->text, QStringLiteral("changed"));
        QCOMPARE(marks->notesIn(0, 6).size(), size_t(2));
        QVERIFY(marks->removeNote(beta));
        QVERIFY(!marks->removeNote(beta));
        QCOMPARE(marks->nextNote(0, true), marks->notes().front().start);
        marks->clearNotes();
        QVERIFY(marks->notes().empty());
    }

    void markersFollowEditsLikeNotes()
    {
        auto doc = document("one two three\n");
        TextMarks *marks = doc->marks();
        QSignalSpy changed(marks, &TextMarks::markersChanged);
        QSignalSpy notesChanged(marks, &TextMarks::notesChanged);
        TextNote marker = note(4, 7, {});
        marker.color = 0x80FF0000;
        const QString id = marks->addMarker(marker);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(notesChanged.count(), 0); // markers and notes are apart
        QVERIFY(marks->notes().empty());
        doc->insert(0, "zero ");
        QCOMPARE(marks->marker(id)->start, 9);
        QCOMPARE(marks->marker(id)->end, 12);
        QVERIFY(marks->setMarkerColor(id, 0x8000FF00));
        QCOMPARE(marks->marker(id)->color, 0x8000FF00u);
        QCOMPARE(marks->markersIn(10, 10).size(), size_t(1)); // the caret inside it
        QCOMPARE(marks->nextMarker(0, true), 9);
        QCOMPARE(marks->removeMarkersIn(0, 5), 0);
        QCOMPARE(marks->removeMarkersIn(11, 11), 1);
        QVERIFY(marks->markers().empty());
    }

    void markersFile()
    {
        NotesFile file;
        file.kind = AnnotationKind::Markers;
        NotedFile entry;
        NoteRecord record;
        record.id = "m";
        record.color = 0x66FFC400;
        record.anchor = {0, 3, 1, 1, "abc", {}, "\n"};
        entry.notes.push_back(record);
        file.put("a.txt", entry);
        const QByteArray json = file.toJson();
        QVERIFY(json.contains("\"wplus-markers\""));
        QVERIFY(json.contains("\"#66ffc400\""));
        NotesFile read;
        QVERIFY(NotesFile::fromJson(json, &read, nullptr, AnnotationKind::Markers));
        QCOMPARE(read.files[0].notes[0].color, 0x66FFC400u);
        QVERIFY(!NotesFile::fromJson(json, &read)); // not a notes file
        QCOMPARE(localNotesFileName(AnnotationKind::Markers), QStringLiteral(".marker.wplus"));
        QVERIFY(userNotesFile("/n", "/x/a.txt", AnnotationKind::Markers).endsWith(".marker.wplus"));
    }

    void fileRoundTrip()
    {
        NotesFile file;
        NotedFile entry;
        entry.size = 12;
        entry.fileModified = QDateTime(QDate(2026, 12, 7), QTime(10, 0), QTimeZone::UTC);
        entry.sha256 = "ab12";
        NoteRecord record;
        record.id = "1";
        record.text = "Grüße\nzweite Zeile";
        record.author = "kurii (pop-os)";
        record.created = record.modified = entry.fileModified;
        record.anchor = {5, 3, 2, 4, "abc", QByteArray("\xE4x", 2) /* not UTF-8: hex */, "\n"};
        entry.notes.push_back(record);
        file.put("sub/a.txt", entry);
        entry.notes.clear();
        file.put("gone.txt", entry); // no notes: no entry
        QCOMPARE(file.files.size(), size_t(1));
        QVERIFY(file.toJson().contains("\"beforeHex\""));

        QTemporaryDir dir;
        const QString path = dir.filePath(".notes.wplus");
        QVERIFY(file.write(path));
        NotesFile read;
        QVERIFY(NotesFile::read(path, &read));
        QCOMPARE(read.files.size(), size_t(1));
        QCOMPARE(read.files[0].path, QStringLiteral("sub/a.txt"));
        QCOMPARE(read.files[0].notes[0], record);
        QCOMPARE(read.files[0].sha256, QStringLiteral("ab12"));
        QVERIFY(read.find("sub/a.txt"));

        QVERIFY(NotesFile::read(dir.filePath("missing"), &read));
        QVERIFY(read.files.empty());
        QString error;
        QVERIFY(!NotesFile::fromJson("{\"x\":1}", &read, &error));
        QVERIFY(!error.isEmpty());
    }

    void keysAndFiles()
    {
        QTemporaryDir dir;
        const QString notes = dir.filePath(".notes.wplus");
        QCOMPARE(notesKey(notes, dir.filePath("a/b.txt")), QStringLiteral("a/b.txt"));
        QCOMPARE(notesKey({}, dir.filePath("b.txt")), QDir::fromNativeSeparators(QFileInfo(dir.filePath("b.txt")).absoluteFilePath()));
        const QString user = userNotesFile(dir.filePath("notes"), dir.filePath("x/report.txt"));
        QVERIFY(user.startsWith(dir.filePath("notes")));
        QVERIFY(QFileInfo(user).fileName().startsWith("report.txt-"));
        QVERIFY(user != userNotesFile(dir.filePath("notes"), dir.filePath("y/report.txt")));
        QVERIFY(!defaultNoteAuthor().isEmpty());

        const QString data = test::writeFile(dir, "h.txt", "abc");
        QCOMPARE(fileSha256(data), QStringLiteral("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
        QVERIFY(fileSha256(dir.filePath("none")).isEmpty());
    }

    void notesAreFoundAgain()
    {
        auto doc = document("first line\nthe value = 42;\nthe value = 43;\nlast\n");
        // On "value" of the second "the value" line.
        const qint64 at = doc->read(0, doc->size()).indexOf("value = 43");
        const NoteAnchor anchor = anchorOf(*doc, at, at + 5);
        QCOMPARE(anchor.selected, QByteArray("value"));
        QCOMPARE(anchor.line, 3);
        QCOMPARE(anchor.column, 5);
        QVERIFY(anchor.before.endsWith("42;\nthe "));
        QVERIFY(anchor.after.startsWith(" = 43;"));

        qint64 start = -1;
        qint64 end = -1;
        QCOMPARE(locateNote(*doc, anchor, &start, &end), TextNote::Place::Kept);
        QCOMPARE(start, at);

        // Lines added above: found again by its text (the "value" with "43" after it, not the first one).
        auto changed = document("new\nfirst line\nmore\nthe value = 42;\nthe value = 43;\nlast\n");
        QCOMPARE(locateNote(*changed, anchor, &start, &end), TextNote::Place::Found);
        QCOMPARE(changed->read(start, end - start), QByteArray("value"));
        QCOMPARE(changed->read(end, 5), QByteArray(" = 43"));

        // A point note between two words.
        const qint64 point = doc->read(0, doc->size()).indexOf("last");
        const NoteAnchor pointAnchor = anchorOf(*doc, point, point);
        QCOMPARE(locateNote(*changed, pointAnchor, &start, &end), TextNote::Place::Found);
        QCOMPARE(start, end);
        QCOMPARE(changed->read(start, 4), QByteArray("last"));

        // Its text gone: its line and column.
        auto gone = document("first line\nsomething else\nentirely new\n");
        QCOMPARE(locateNote(*gone, anchor, &start, &end), TextNote::Place::Lost);
        QCOMPARE(start, gone->read(0, gone->size()).indexOf("entirely") + 4);
        QCOMPARE(start, end);
    }

    void aShortWordNeedsItsContext()
    {
        auto doc = document("a b a c a d\n");
        const NoteAnchor anchor = anchorOf(*doc, 4, 5); // the middle "a"
        qint64 start = -1;
        qint64 end = -1;
        // The text around it changed completely, "a" is everywhere: not trusted.
        auto changed = document("x a y a z\nfoo\n");
        QCOMPARE(locateNote(*changed, anchor, &start, &end), TextNote::Place::Lost);
        // Still there with its context, only moved.
        auto moved = document("zz\na b a c a d\n");
        QCOMPARE(locateNote(*moved, anchor, &start, &end), TextNote::Place::Found);
        QCOMPARE(start, 7);
    }
};

QTEST_MAIN(TestNotes)
#include "tst_notes.moc"
