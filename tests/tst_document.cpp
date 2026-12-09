#include "TestUtil.h"
#include "core/Document.h"

#include <QElapsedTimer>
#include <QSignalSpy>

#include <chrono>
#include <thread>
#include <QtTest>

using namespace wplus;

namespace {

QByteArray contents(const Document &document)
{
    return document.read(0, document.size());
}

// Lines of equal length, so the expected offsets are easy to compute.
QByteArray numberedLines(qint64 count)
{
    QByteArray data;
    data.reserve(count * 21);
    for (qint64 i = 0; i < count; ++i)
        data.append(QByteArray::number(i).rightJustified(10, '0')).append(" log line\n");
    return data;
}

} // namespace

class TestDocument : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;
    int m_files = 0;

    QString file(const QByteArray &content)
    {
        return test::writeFile(m_dir, QStringLiteral("doc%1.txt").arg(m_files++), content);
    }

private slots:
    void newDocumentIsEmpty()
    {
        Document document;
        QCOMPARE(document.size(), 0);
        QCOMPARE(document.lineCount(), 1);
        QVERIFY(!document.isModified());
        QVERIFY(!document.canUndo());
    }

    void loadReadsLines()
    {
        Document document;
        QVERIFY(document.load(file("first\nsecond\r\nthird")));
        QCOMPARE(document.lineCount(), 3);
        QCOMPARE(document.lineStart(1), 6);
        QCOMPARE(document.lineStart(2), 14);
        QCOMPARE(document.lineOfOffset(10), 1);
    }

    void detectsLineEnding()
    {
        Document unix;
        QVERIFY(unix.load(file("a\nb\r\n")));
        QCOMPARE(unix.lineEnding(), Document::LineEnding::LF);
        Document windows;
        QVERIFY(windows.load(file("a\r\nb\n")));
        QCOMPARE(windows.lineEnding(), Document::LineEnding::CRLF);
    }

    void missingFileReportsAnError()
    {
        Document document;
        QString error;
        QVERIFY(!document.load(m_dir.filePath("does-not-exist.txt"), &error));
        QVERIFY(!error.isEmpty());
    }

    void undoAndRedo()
    {
        Document document;
        QVERIFY(document.load(file("Hello World")));
        document.replace(6, 5, "there");
        QCOMPARE(contents(document), QByteArray("Hello there"));
        QVERIFY(document.isModified());

        QCOMPARE(document.undo(), 11);
        QCOMPARE(contents(document), QByteArray("Hello World"));
        QVERIFY(!document.isModified());

        QCOMPARE(document.redo(), 11);
        QCOMPARE(contents(document), QByteArray("Hello there"));
        QVERIFY(!document.canRedo());
    }

    void typingIsOneUndoStep()
    {
        Document document;
        document.insert(0, "a");
        document.insert(1, "b");
        document.insert(2, "c");
        document.breakUndoGroup();
        document.insert(3, "d");
        QCOMPARE(contents(document), QByteArray("abcd"));
        document.undo();
        QCOMPARE(contents(document), QByteArray("abc"));
        document.undo();
        QCOMPARE(contents(document), QByteArray());
    }

    void backspacesAreOneUndoStep()
    {
        Document document;
        QVERIFY(document.load(file("abcdef")));
        document.remove(5, 1);
        document.remove(4, 1);
        document.remove(3, 1);
        QCOMPARE(contents(document), QByteArray("abc"));
        document.undo();
        QCOMPARE(contents(document), QByteArray("abcdef"));
    }

    void saveKeepsEveryByte()
    {
        const QByteArray original("A\0B\xE4\r\nline\xFF\xFE\n\x1B[0m", 16);
        const QString path = file(original);
        Document document;
        QVERIFY(document.load(path));
        document.insert(2, "+");
        document.remove(2, 1);
        document.insert(document.size(), "end");
        QString error;
        QVERIFY2(document.save(&error), qPrintable(error));
        QCOMPARE(test::readFile(path), original + "end");
        QVERIFY(!document.isModified());
    }

    void undoAfterSaveRestoresTheOldText()
    {
        // The removed text came from the file that saving replaced.
        const QString path = file("Hello World");
        Document document;
        QVERIFY(document.load(path));
        document.remove(5, 6);
        QVERIFY(document.save());
        QCOMPARE(test::readFile(path), QByteArray("Hello"));

        document.undo();
        QCOMPARE(contents(document), QByteArray("Hello World"));
        QVERIFY(document.isModified());
        QVERIFY(document.save());
        QCOMPARE(test::readFile(path), QByteArray("Hello World"));
    }

    void saveAsSwitchesTheFile()
    {
        const QString original = file("text");
        const QString copy = m_dir.filePath("copy.txt");
        Document document;
        QVERIFY(document.load(original));
        document.insert(0, "new ");
        QSignalSpy pathSpy(&document, &Document::filePathChanged);
        QVERIFY(document.saveAs(copy));
        QCOMPARE(pathSpy.count(), 1);
        QCOMPARE(document.displayName(), QStringLiteral("copy.txt"));
        QCOMPARE(test::readFile(copy), QByteArray("new text"));
        QCOMPARE(test::readFile(original), QByteArray("text"));
    }

    void modifiedStateFollowsUndo()
    {
        Document document;
        QVERIFY(document.load(file("x")));
        QSignalSpy spy(&document, &Document::modificationChanged);
        document.insert(1, "y");
        QVERIFY(document.isModified());
        QVERIFY(document.save());
        QVERIFY(!document.isModified());
        document.insert(2, "z");
        document.undo();
        QVERIFY(!document.isModified());
        document.undo(); // before the save point
        QVERIFY(document.isModified());
        QCOMPARE(spy.count(), 5);
    }

    void changeBarStates()
    {
        Document document;
        QVERIFY(document.load(file("a\nb\nc\n")));
        document.insert(document.lineStart(1), "B");
        QCOMPARE(document.lineState(0), ChangeTracker::State::Unchanged);
        QCOMPARE(document.lineState(1), ChangeTracker::State::Modified);
        QVERIFY(document.save());
        QCOMPARE(document.lineState(1), ChangeTracker::State::Saved);
    }

    void newlinesUpdateTheLineCount()
    {
        Document document;
        QVERIFY(document.load(file("one line")));
        QSignalSpy spy(&document, &Document::lineCountChanged);
        document.insert(3, "\n");
        QCOMPARE(document.lineCount(), 2);
        QCOMPARE(document.lineStart(1), 4);
        document.undo();
        QCOMPARE(document.lineCount(), 1);
        QCOMPARE(spy.count(), 2);
    }

    void largeFilesAreIndexedInTheBackground()
    {
        const qint64 lines = 1'000'000; // 20 MB, above the synchronous limit
        const QByteArray data = numberedLines(lines);
        QVERIFY(data.size() > Document::kSynchronousIndexLimit);
        const QString path = file(data);

        Document document;
        QSignalSpy finished(&document, &Document::indexingFinished);
        QElapsedTimer timer;
        timer.start();
        QVERIFY(document.load(path));
        const qint64 loadMs = timer.elapsed();
        QVERIFY(document.isIndexing());
        QVERIFY(document.isReadOnly());
        document.insert(0, "ignored while indexing");
        QCOMPARE(document.read(0, 10), QByteArray("0000000000"));

        QVERIFY(finished.wait(60000));
        qInfo("load: %lld ms, indexed after: %lld ms", loadMs, timer.elapsed());
        QVERIFY(!document.isIndexing());
        QCOMPARE(document.lineCount(), lines + 1);
        QCOMPARE(document.lineStart(lines / 2), (lines / 2) * 20);
        QCOMPARE(document.lineOfOffset(data.size() - 1), lines - 1);

        document.insert(0, "x");
        QCOMPARE(document.lineStart(1), 21);
    }

    void otherProcessesCanStillWriteAndRename()
    {
        const QString path = file("log line 1\n");
        Document document;
        QVERIFY(document.load(path));

        QFile writer(path);
        QVERIFY(writer.open(QIODevice::Append));
        QCOMPARE(writer.write("log line 2\n"), 11);
        writer.close();

        const QString rotated = path + ".1";
        QVERIFY(QFile::rename(path, rotated));
        QCOMPARE(contents(document), QByteArray("log line 1\n"));
    }

    // --- changes by other programs

    static void append(const QString &path, const QByteArray &bytes)
    {
        QFile writer(path);
        QVERIFY(writer.open(QIODevice::Append));
        QCOMPARE(writer.write(bytes), bytes.size());
    }

    void ownSaveIsNoExternalChange()
    {
        const QString path = file("a\n");
        Document document;
        QVERIFY(document.load(path));
        QCOMPARE(document.diskChange(), Document::DiskChange::None);
        document.insert(0, "b");
        QVERIFY(document.save());
        QCOMPARE(document.diskChange(), Document::DiskChange::None);
        QVERIFY(document.saveAs(m_dir.filePath("other.txt")));
        QCOMPARE(document.diskChange(), Document::DiskChange::None);
    }

    void detectsAppendChangeAndRemoval()
    {
        const QString path = file("line 1\n");
        Document document;
        QVERIFY(document.load(path));

        append(path, "line 2\n");
        QCOMPARE(document.diskChange(), Document::DiskChange::Appended);

        test::writeFile(m_dir, QFileInfo(path).fileName(), "other content, longer than before\n");
        QCOMPARE(document.diskChange(), Document::DiskChange::Changed);

        QVERIFY(QFile::remove(path));
        QCOMPARE(document.diskChange(), Document::DiskChange::Removed);
        document.keepDespiteDiskChange();
        QVERIFY(document.isModified());
        QCOMPARE(document.diskChange(), Document::DiskChange::None); // not asked again

        test::writeFile(m_dir, QFileInfo(path).fileName(), "back\n");
        QCOMPARE(document.diskChange(), Document::DiskChange::Changed);
    }

    void smallFilesAreNotAffectedByLaterWrites()
    {
        const QString path = file("original text\n");
        Document document;
        QVERIFY(document.load(path));
        QVERIFY(!document.snapshot().original()); // copied into memory, no open handle
        QTest::qWait(1100); // a new modification time even on file systems with coarse timestamps
        {
            QFile writer(path); // overwritten in place (no new file)
            QVERIFY(writer.open(QIODevice::ReadWrite));
            writer.write("XXXXXXXX");
        }
        QCOMPARE(contents(document), QByteArray("original text\n"));
        QCOMPARE(document.diskChange(), Document::DiskChange::Changed);
        QVERIFY(document.reload());
        QCOMPARE(contents(document), QByteArray("XXXXXXXX text\n"));
        QVERIFY(!document.isModified());
    }

    void appendLoadsOnlyTheNewPart()
    {
        const QString path = file("line 1\n");
        Document document;
        QVERIFY(document.load(path));
        append(path, "line 2\nline 3");
        QVERIFY(document.appendFromDisk());
        QCOMPARE(contents(document), QByteArray("line 1\nline 2\nline 3"));
        QCOMPARE(document.lineCount(), 3);
        QVERIFY(!document.isModified());
        QCOMPARE(document.diskChange(), Document::DiskChange::None);

        document.insert(0, "x"); // a modified document is not extended
        append(path, "\nline 4");
        QVERIFY(!document.appendFromDisk());
    }

    void appendToALargeFileKeepsReferringToTheFile()
    {
        const qint64 lines = 500'000; // 10 MB: stays on disk
        const QString path = file(numberedLines(lines));
        Document document;
        QSignalSpy finished(&document, &Document::indexingFinished);
        QVERIFY(document.load(path));
        QVERIFY(finished.wait(60000));
        QVERIFY(document.snapshot().original());

        append(path, "appended 1\nappended 2\n");
        QCOMPARE(document.diskChange(), Document::DiskChange::Appended);
        QVERIFY(document.appendFromDisk());
        QCOMPARE(document.lineCount(), lines + 3);
        QCOMPARE(document.read(document.lineStart(lines), 11), QByteArray("appended 1\n"));
        QCOMPARE(document.size(), lines * 20 + 22);
        const PieceTable snapshot = document.snapshot();
        for (const Piece &piece : snapshot.pieces())
            QVERIFY(piece.source == Piece::Source::Original); // nothing copied into memory
    }

    // Follow mode: the size comes from the open file, the end of the old content is
    // compared instead of the time stamp, and a large append is loaded in parts.
    void exactDiskChangeAndAppendingInParts()
    {
        const QString path = file("start\n");
        Document document;
        QVERIFY(document.load(path));
        QCOMPARE(document.diskChange(true), Document::DiskChange::None);
        append(path, QByteArray(100, 'x') + '\n');
        QCOMPARE(document.diskChange(true), Document::DiskChange::Appended);
        QVERIFY(document.appendFromDisk(nullptr, 30));
        QCOMPARE(document.size(), 6 + 30);
        QCOMPARE(document.diskChange(true), Document::DiskChange::Appended); // the rest is still waiting
        QVERIFY(document.appendFromDisk(nullptr, 1000));
        QCOMPARE(document.size(), 6 + 101);
        QCOMPARE(document.lineCount(), 3);
        QCOMPARE(document.diskChange(true), Document::DiskChange::None);
        QCOMPARE(document.diskChange(), Document::DiskChange::None);
        // Same size, other end: changed; smaller (a rotated log): changed.
        test::writeFile(m_dir, QFileInfo(path).fileName(), "START\n" + QByteArray(100, 'y') + '\n');
        QCOMPARE(document.diskChange(true), Document::DiskChange::Changed);
        test::writeFile(m_dir, QFileInfo(path).fileName(), "new\n");
        QCOMPARE(document.diskChange(true), Document::DiskChange::Changed);
    }

    void writeProtectionBlocksEditsButNotReloads()
    {
        const QString path = file("protected\n");
        Document document;
        QVERIFY(document.load(path));
        document.insert(0, "x");
        QSignalSpy changed(&document, &Document::writeProtectionChanged);
        document.setWriteProtected(true);
        QCOMPARE(changed.count(), 1);
        QVERIFY(document.isReadOnly());
        QVERIFY(!document.canUndo());
        document.insert(0, "blocked");
        QCOMPARE(document.undo(), -1);
        QCOMPARE(contents(document), QByteArray("xprotected\n"));
        QVERIFY(!document.reinterpret(TextEncoding{Encoding::Utf8, true})); // a BOM would change the file
        QString error;
        QVERIFY(!document.convertTo(TextEncoding{Encoding::Utf16LE, true}, &error));
        QCOMPARE(error, QStringLiteral("The document is read-only."));

        QVERIFY(document.reload()); // loading the file again is allowed and keeps the protection
        QVERIFY(document.isWriteProtected());
        append(path, "appended\n");
        QVERIFY(document.appendFromDisk());
        QCOMPARE(contents(document), QByteArray("protected\nappended\n"));

        document.setWriteProtected(false);
        document.insert(0, "y");
        QCOMPARE(contents(document), QByteArray("yprotected\nappended\n"));
    }

    // classic Mac files (CR only) have lines; LF in memory, CR on disk again.
    void crOnlyFilesHaveLines()
    {
        Document document;
        const QString path = file("a\rb\rc\r");
        QVERIFY(document.load(path));
        QCOMPARE(document.lineEnding(), Document::LineEnding::CR);
        QCOMPARE(document.lineCount(), qint64(4));
        QCOMPARE(contents(document), QByteArray("a\nb\nc\n"));
        QCOMPARE(document.lineEndingBytes(), QByteArray("\n"));
        QVERIFY(!document.isModified());
        document.insert(2, "x" + document.lineEndingBytes());
        QVERIFY(document.save());
        QFile saved(path);
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(saved.readAll(), QByteArray("a\rx\rb\rc\r"));
        saved.close();
        QCOMPARE(contents(document), QByteArray("a\nx\nb\nc\n")); // still LF in memory
        QVERIFY(document.reload());
        QCOMPARE(document.lineCount(), qint64(5));
        QCOMPARE(document.diskChange(), Document::DiskChange::None);

        // To CR and back.
        Document unix;
        const QString lf = file("1\n2\n");
        QVERIFY(unix.load(lf));
        QVERIFY(unix.convertLineEndings(Document::LineEnding::CR));
        QCOMPARE(contents(unix), QByteArray("1\n2\n"));
        QVERIFY(unix.save());
        QFile converted(lf);
        QVERIFY(converted.open(QIODevice::ReadOnly));
        QCOMPARE(converted.readAll(), QByteArray("1\r2\r"));
        QVERIFY(unix.convertLineEndings(Document::LineEnding::CRLF));
        QCOMPARE(contents(unix), QByteArray("1\r\n2\r\n"));

        // Binary files keep their bytes (the hex view shows them).
        Document binary;
        QVERIFY(binary.load(file(QByteArray("\x89PNG\r\x00\x01\r", 8))));
        QCOMPARE(binary.lineEnding(), Document::platformLineEnding());
        QCOMPARE(contents(binary), QByteArray("\x89PNG\r\x00\x01\r", 8));

        // A lone CR in a file with LF stays a character.
        Document both;
        QVERIFY(both.load(file("a\rb\nc")));
        QCOMPARE(both.lineEnding(), Document::LineEnding::LF);
        QCOMPARE(both.lineCount(), qint64(2));
    }

    // CR LF and LF in one text are noticed (status bar: "Mixed").
    void mixedLineEndingsAreNoticed()
    {
        Document document;
        QVERIFY(document.load(file("a\r\nb\nc\r\n")));
        QVERIFY(document.hasMixedLineEndings());
        QVERIFY(document.convertLineEndings(Document::LineEnding::CRLF));
        QVERIFY(!document.hasMixedLineEndings());
        document.undo();
        QVERIFY(document.hasMixedLineEndings());

        Document uniform;
        QVERIFY(uniform.load(file("a\nb\n")));
        QVERIFY(!uniform.hasMixedLineEndings());
        uniform.insert(0, "x\r\n"); // pasted from elsewhere
        QVERIFY(uniform.hasMixedLineEndings());
        uniform.undo();
        QVERIFY(!uniform.hasMixedLineEndings());
        uniform.insert(0, "y\n");
        QVERIFY(!uniform.hasMixedLineEndings());
    }

    // every line break converted, one undo step that also restores the setting.
    void lineEndingsAreConverted()
    {
        Document document;
        QVERIFY(document.load(file("a\r\nb\nc\rd\r\n")));
        QCOMPARE(document.lineEnding(), Document::LineEnding::CRLF);
        QVERIFY(document.convertLineEndings(Document::LineEnding::LF));
        QCOMPARE(contents(document), QByteArray("a\nb\nc\rd\n")); // a lone CR stays
        QCOMPARE(document.lineEnding(), Document::LineEnding::LF);
        QVERIFY(document.isModified());
        document.undo();
        QCOMPARE(contents(document), QByteArray("a\r\nb\nc\rd\r\n"));
        QCOMPARE(document.lineEnding(), Document::LineEnding::CRLF);
        QVERIFY(!document.isModified());
        document.redo();
        QCOMPARE(document.lineEnding(), Document::LineEnding::LF);
        // The current ending makes mixed endings uniform.
        document.undo();
        QVERIFY(document.convertLineEndings(Document::LineEnding::CRLF));
        QCOMPARE(contents(document), QByteArray("a\r\nb\r\nc\rd\r\n"));
        // Nothing to do: no undo step.
        const bool couldRedo = document.canRedo();
        QVERIFY(document.convertLineEndings(Document::LineEnding::CRLF));
        QCOMPARE(document.canRedo(), couldRedo);
        document.undo();
        QCOMPARE(contents(document), QByteArray("a\r\nb\nc\rd\r\n"));

        document.setWriteProtected(true);
        QString error;
        QVERIFY(!document.convertLineEndings(Document::LineEnding::LF, &error));
        QVERIFY(!error.isEmpty());
    }

    void reloadKeepsTheEncoding()
    {
        const QString path = file("caf\xE9\n"); // Windows-1252
        Document document;
        DocumentLoadOptions options;
        options.encoding = TextEncoding{Encoding::Iso8859_1};
        QVERIFY(document.load(path, nullptr, options));
        test::writeFile(m_dir, QFileInfo(path).fileName(), "na\xEFve\n");
        QVERIFY(document.reload());
        QCOMPARE(document.encoding().encoding, Encoding::Iso8859_1);
        QCOMPARE(contents(document), QByteArray("na\xEFve\n"));
    }

    // Bug 2026-11-11: saving failed with "access denied" when another program (virus
    // scanner, indexer, sync tool) held the file for a moment; it is tried again now.
    void saveWaitsForABrieflyLockedFile()
    {
#ifndef Q_OS_WIN
        QSKIP("replacing an open file only fails on Windows");
#else
        const QString path = test::writeFile(m_dir, "locked.txt", "old\n");
        Document document;
        QVERIFY(document.load(path));
        document.insert(0, "new ");
        // A handle without delete sharing (like QFile's) blocks replacing the file.
        auto holder = std::make_unique<QFile>(path);
        QVERIFY(holder->open(QIODevice::ReadOnly));
        std::thread release([&holder] {
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            holder->close();
        });
        QString error;
        const bool saved = document.save(&error);
        release.join();
        QVERIFY2(saved, qPrintable(error));
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("new old\n"));
        file.close();

        // Held all the time: it fails after the retries, with the reason.
        QVERIFY(holder->open(QIODevice::ReadOnly));
        document.insert(0, "x");
        QElapsedTimer timer;
        timer.start();
        QVERIFY(!document.save(&error));
        QVERIFY(!error.isEmpty());
        QVERIFY(timer.elapsed() >= 1000);
        QVERIFY(document.isModified());
        QCOMPARE(contents(document), QByteArray("xnew old\n")); // the text is still readable
        holder->close();
        QVERIFY(document.save(&error));
#endif
    }
};

QTEST_GUILESS_MAIN(TestDocument)
#include "tst_document.moc"
