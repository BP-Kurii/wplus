// Folder comparison: which files are identical, different or only on one side,
// folders summarizing what is in them, skipped folders, the size-and-date mode, cancelling.

#include "TestUtil.h"
#include "core/FolderCompare.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

using namespace wplus;

namespace {

void put(const QString &path, const QByteArray &bytes)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(bytes);
}

int find(const FolderComparison &result, const QString &relative)
{
    for (int i = 1; i < int(result.entries.size()); ++i)
        if (result.relativePath(i) == relative)
            return i;
    return -1;
}

FolderEntry::Status statusOf(const FolderComparison &result, const QString &relative)
{
    const int index = find(result, relative);
    return index < 0 ? FolderEntry::Status(255) : result.entries[size_t(index)].status;
}

} // namespace

class TestFolderCompare : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;
    QString left() const { return m_dir.filePath("left"); }
    QString right() const { return m_dir.filePath("right"); }

private slots:
    void init()
    {
        QDir(left()).removeRecursively();
        QDir(right()).removeRecursively();
        put(left() + "/same.txt", "hello\n");
        put(right() + "/same.txt", "hello\n");
        put(left() + "/sameSize.txt", "abc\n");
        put(right() + "/sameSize.txt", "abd\n");
        put(left() + "/longer.txt", "abc\n");
        put(right() + "/longer.txt", "abcdef\n");
        put(left() + "/onlyLeft.json", "{}");
        put(right() + "/onlyRight.md", "# x");
        put(left() + "/sub/deep/a.txt", "a");
        put(right() + "/sub/deep/a.txt", "a");
        put(left() + "/changed/b.txt", "b");
        put(right() + "/changed/b.txt", "B");
        put(left() + "/newFolder/c.txt", "c");
        put(left() + "/.git/HEAD", "ref");
        put(right() + "/node_modules/x/index.js", "x");
    }

    void statusOfFilesAndFolders()
    {
        std::atomic_bool cancel = false;
        const FolderComparison result = compareFolders(left(), right(), {{".git", "node_*"}, true}, cancel);
        QVERIFY(!result.cancelled);
        QCOMPARE(statusOf(result, "same.txt"), FolderEntry::Status::Same);
        QCOMPARE(statusOf(result, "sameSize.txt"), FolderEntry::Status::Different);
        QCOMPARE(statusOf(result, "longer.txt"), FolderEntry::Status::Different);
        QCOMPARE(statusOf(result, "onlyLeft.json"), FolderEntry::Status::LeftOnly);
        QCOMPARE(statusOf(result, "onlyRight.md"), FolderEntry::Status::RightOnly);
        QCOMPARE(statusOf(result, "sub"), FolderEntry::Status::Same);
        QCOMPARE(statusOf(result, "sub/deep/a.txt"), FolderEntry::Status::Same);
        QCOMPARE(statusOf(result, "changed"), FolderEntry::Status::Different);
        QCOMPARE(statusOf(result, "newFolder"), FolderEntry::Status::LeftOnly);
        QCOMPARE(statusOf(result, "newFolder/c.txt"), FolderEntry::Status::LeftOnly);
        QCOMPARE(find(result, ".git"), -1);         // skipped
        QCOMPARE(find(result, "node_modules"), -1); // wildcards
        // The roots: 6 files differ or are on one side only.
        QCOMPARE(result.entries[0].status, FolderEntry::Status::Different);
        QCOMPARE(result.entries[0].differences, 6);
        QCOMPARE(result.entries[size_t(find(result, "changed"))].differences, 1);
        QCOMPARE(result.fileCount(FolderEntry::Status::Same), 2);
        QCOMPARE(result.fileCount(FolderEntry::Status::LeftOnly), 2);
        // Folders first, then the files, by name.
        QStringList top;
        for (const int child : result.entries[0].children)
            top << result.entries[size_t(child)].name;
        QCOMPARE(top, QStringList({"changed", "newFolder", "sub", "longer.txt", "onlyLeft.json", "onlyRight.md",
                                   "same.txt", "sameSize.txt"}));
        QCOMPARE(QDir::cleanPath(result.leftPath(find(result, "sub/deep/a.txt"))), QDir::cleanPath(left() + "/sub/deep/a.txt"));
        QCOMPARE(QDir::cleanPath(result.rightPath(find(result, "onlyRight.md"))), QDir::cleanPath(right() + "/onlyRight.md"));
        const FolderEntry &longer = result.entries[size_t(find(result, "longer.txt"))];
        QCOMPARE(longer.leftSize, 4);
        QCOMPARE(longer.rightSize, 7);
        QVERIFY(longer.leftModified > 0);
    }

    void aFileAndAFolderOfTheSameNameAreTwoEntries()
    {
        put(left() + "/thing", "file");
        put(right() + "/thing/inside.txt", "x");
        std::atomic_bool cancel = false;
        const FolderComparison result = compareFolders(left(), right(), {}, cancel);
        int files = 0;
        int folders = 0;
        for (const int child : result.entries[0].children) {
            const FolderEntry &entry = result.entries[size_t(child)];
            if (entry.name == "thing")
                (entry.folder ? folders : files)++;
        }
        QCOMPARE(files, 1);
        QCOMPARE(folders, 1);
    }

    void sizeAndDateMode()
    {
        // Same size, different bytes, same time: counted as identical without reading.
        const QDateTime time = QDateTime::currentDateTimeUtc().addDays(-1);
        for (const QString &side : {left(), right()}) {
            QFile file(side + "/sameSize.txt");
            QVERIFY(file.open(QIODevice::ReadWrite));
            QVERIFY(file.setFileTime(time, QFileDevice::FileModificationTime));
        }
        std::atomic_bool cancel = false;
        QCOMPARE(statusOf(compareFolders(left(), right(), {{}, false}, cancel), "sameSize.txt"), FolderEntry::Status::Same);
        QCOMPARE(statusOf(compareFolders(left(), right(), {{}, true}, cancel), "sameSize.txt"), FolderEntry::Status::Different);
    }

    void contentsOfLargeFilesAndProgress()
    {
        QByteArray big(700 * 1024, 'x');
        put(left() + "/big.bin", big);
        big[600 * 1024] = 'y'; // in the third block
        put(right() + "/big.bin", big);
        std::atomic_bool cancel = false;
        qint64 last = 0;
        qint64 total = 0;
        const FolderComparison result = compareFolders(left(), right(), {}, cancel, [&](qint64 done, qint64 all) {
            QVERIFY(done >= last);
            last = done;
            total = all;
        });
        QCOMPARE(statusOf(result, "big.bin"), FolderEntry::Status::Different);
        QVERIFY(total >= 700 * 1024);
        bool error = true;
        QVERIFY(sameFileContents(left() + "/same.txt", right() + "/same.txt", cancel, &error));
        QVERIFY(!error);
        QVERIFY(!sameFileContents(left() + "/missing", right() + "/same.txt", cancel, &error));
        QVERIFY(error);
    }

    void oneSideMissing()
    {
        std::atomic_bool cancel = false;
        const FolderComparison result = compareFolders(left(), m_dir.filePath("nothing"), {}, cancel);
        QVERIFY(!result.entries[0].inRight);
        QCOMPARE(statusOf(result, "same.txt"), FolderEntry::Status::LeftOnly);
    }

    // files and folders copied to the other side; the modification time is kept.
    void copiesToTheOtherSide()
    {
        const std::atomic_bool cancel{false};
        FolderComparison result = compareFolders(left(), right(), {}, cancel);
        const std::vector<int> entries{find(result, "newFolder"), find(result, "changed/b.txt"), find(result, "onlyRight.md"),
                                       find(result, "changed")}; // changed/b.txt twice (also inside its folder)
        const FolderCopyPlan plan = planFolderCopy(result, entries, FolderSide::Left);
        QCOMPARE(plan.files.size(), size_t(2)); // newFolder/c.txt, changed/b.txt; onlyRight.md is not on the left
        QCOMPARE(plan.folders.size(), size_t(1));
        QCOMPARE(plan.replaced, 1);
        QCOMPARE(plan.bytes, qint64(2));
        QFile::setPermissions(left() + "/changed/b.txt", QFile::ReadOwner | QFile::WriteOwner);
        const QDateTime old = QDateTime::currentDateTimeUtc().addDays(-3);
        {
            QFile b(left() + "/changed/b.txt");
            QVERIFY(b.open(QIODevice::ReadWrite));
            QVERIFY(b.setFileTime(old, QFileDevice::FileModificationTime));
        }
        qint64 last = 0;
        const FolderCopyResult copied = copyFolderEntries(result, plan, FolderSide::Left, cancel, [&](qint64 done, qint64 total) {
            QCOMPARE(total, qint64(2));
            last = done;
        });
        QVERIFY2(copied.failed.isEmpty(), qPrintable(copied.failed.join('\n')));
        QCOMPARE(copied.copied, 2);
        QCOMPARE(last, qint64(2));
        QCOMPARE(copied.written.size(), 2);
        QVERIFY(!QFile::exists(right() + "/changed/b.txt.wplus-part"));
        QCOMPARE(QFileInfo(right() + "/changed/b.txt").lastModified().toSecsSinceEpoch(), old.toSecsSinceEpoch());

        result = compareFolders(left(), right(), {}, cancel);
        QCOMPARE(statusOf(result, "newFolder/c.txt"), FolderEntry::Status::Same);
        QCOMPARE(statusOf(result, "changed/b.txt"), FolderEntry::Status::Same);
        QCOMPARE(statusOf(result, "onlyRight.md"), FolderEntry::Status::RightOnly); // nothing deleted
        FolderCompareOptions bySizeAndTime;
        bySizeAndTime.compareContents = false;
        QCOMPARE(statusOf(compareFolders(left(), right(), bySizeAndTime, cancel), "changed/b.txt"), FolderEntry::Status::Same);

        // From the right: an empty folder is made too.
        QDir().mkpath(right() + "/empty");
        result = compareFolders(left(), right(), {}, cancel);
        const FolderCopyPlan back = planFolderCopy(result, {find(result, "empty"), find(result, "onlyRight.md")}, FolderSide::Right);
        QCOMPARE(copyFolderEntries(result, back, FolderSide::Right, cancel).copied, 1);
        QVERIFY(QFileInfo(left() + "/empty").isDir());
        QCOMPARE(QFile(left() + "/onlyRight.md").size(), qint64(3));
    }

    void aCopyThatFailsKeepsTheOldFile()
    {
#ifdef Q_OS_UNIX
        const std::atomic_bool cancel{false};
        const FolderComparison result = compareFolders(left(), right(), {}, cancel);
        QFile::setPermissions(right() + "/changed", QFile::ReadOwner | QFile::ExeOwner); // no new files in it
        const FolderCopyPlan plan = planFolderCopy(result, {find(result, "changed/b.txt")}, FolderSide::Left);
        const FolderCopyResult copied = copyFolderEntries(result, plan, FolderSide::Left, cancel);
        QFile::setPermissions(right() + "/changed", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        if (copied.copied == 1)
            QSKIP("the folder could still be written (running as root?)");
        QCOMPARE(copied.failed.size(), 1);
        QFile b(right() + "/changed/b.txt");
        QVERIFY(b.open(QIODevice::ReadOnly));
        QCOMPARE(b.readAll(), QByteArray("B"));
#else
        QSKIP("folder permissions are a Unix test");
#endif
    }

    void cancelled()
    {
        std::atomic_bool cancel = true;
        const FolderComparison result = compareFolders(left(), right(), {}, cancel);
        QVERIFY(result.cancelled);
    }
};

QTEST_GUILESS_MAIN(TestFolderCompare)
#include "tst_foldercompare.moc"
