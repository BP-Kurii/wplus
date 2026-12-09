#include "FolderCompare.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QTimeZone>

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace wplus {

namespace {

constexpr qint64 kBlock = 256 * 1024;

#ifdef Q_OS_WIN
constexpr Qt::CaseSensitivity kNames = Qt::CaseInsensitive; // a.txt and A.TXT are one file
#else
constexpr Qt::CaseSensitivity kNames = Qt::CaseSensitive;
#endif

struct Scan
{
    FolderComparison &result;
    const std::atomic_bool &cancel;
    QList<QRegularExpression> skip;
    std::vector<int> pairs; // files on both sides whose contents are still to be compared
    qint64 pairBytes = 0;

    bool skipped(const QString &name) const
    {
        return std::any_of(skip.begin(), skip.end(), [&](const QRegularExpression &p) { return p.match(name).hasMatch(); });
    }

    static QFileInfoList list(const QString &folder)
    {
        if (folder.isEmpty())
            return {};
        return QDir(folder).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDir::NoSort);
    }

    void folder(int index, const QString &leftFolder, const QString &rightFolder)
    {
        if (cancel)
            return;
        struct Side
        {
            QFileInfo left;
            QFileInfo right;
        };
        std::vector<Side> found; // one per name and kind (a file and a folder of the same name are two)
        QHash<QString, size_t> byName;
        const auto add = [&](const QFileInfo &info, bool left) {
            const bool isFolder = info.isDir();
            if (isFolder && skipped(info.fileName()))
                return;
            const QString key = QLatin1Char(isFolder ? 'd' : 'f')
                              + (kNames == Qt::CaseInsensitive ? info.fileName().toCaseFolded() : info.fileName());
            if (const auto it = byName.constFind(key); it != byName.cend()) {
                (left ? found[*it].left : found[*it].right) = info;
                return;
            }
            byName.insert(key, found.size());
            found.push_back(left ? Side{info, {}} : Side{{}, info});
        };
        for (const QFileInfo &info : list(leftFolder))
            add(info, true);
        for (const QFileInfo &info : list(rightFolder))
            add(info, false);
        std::sort(found.begin(), found.end(), [](const Side &a, const Side &b) {
            const QFileInfo &x = a.left.filePath().isEmpty() ? a.right : a.left;
            const QFileInfo &y = b.left.filePath().isEmpty() ? b.right : b.left;
            if (x.isDir() != y.isDir())
                return x.isDir();
            const int byName = x.fileName().compare(y.fileName(), Qt::CaseInsensitive);
            return byName != 0 ? byName < 0 : x.fileName() < y.fileName();
        });
        for (const Side &side : found) {
            FolderEntry entry;
            const QFileInfo &any = side.left.filePath().isEmpty() ? side.right : side.left;
            entry.name = any.fileName();
            entry.folder = any.isDir();
            entry.inLeft = !side.left.filePath().isEmpty();
            entry.inRight = !side.right.filePath().isEmpty();
            if (!entry.folder) {
                if (entry.inLeft) {
                    entry.leftSize = side.left.size();
                    entry.leftModified = side.left.lastModified(QTimeZone::UTC).toMSecsSinceEpoch();
                }
                if (entry.inRight) {
                    entry.rightSize = side.right.size();
                    entry.rightModified = side.right.lastModified(QTimeZone::UTC).toMSecsSinceEpoch();
                }
            }
            entry.status = !entry.inRight ? FolderEntry::Status::LeftOnly
                         : !entry.inLeft  ? FolderEntry::Status::RightOnly
                                          : FolderEntry::Status::Same;
            entry.parent = index;
            const int child = int(result.entries.size());
            result.entries.push_back(entry);
            result.entries[size_t(index)].children.push_back(child);
            if (entry.folder) {
                // Links to folders are listed but not followed (no loops).
                if (!side.left.isSymLink() && !side.right.isSymLink())
                    folder(child, entry.inLeft ? side.left.filePath() : QString(),
                           entry.inRight ? side.right.filePath() : QString());
            } else if (entry.inLeft && entry.inRight) {
                if (entry.leftSize != entry.rightSize) {
                    result.entries[size_t(child)].status = FolderEntry::Status::Different;
                } else {
                    pairs.push_back(child);
                    pairBytes += entry.leftSize;
                }
            }
            if (cancel)
                return;
        }
    }

    // Folders get their status from what is in them; returns the differences below `index`.
    int summarize(int index)
    {
        FolderEntry &entry = result.entries[size_t(index)];
        if (!entry.folder)
            return entry.status == FolderEntry::Status::Same ? 0 : 1;
        int differences = 0;
        for (const int child : entry.children)
            differences += summarize(child);
        FolderEntry &self = result.entries[size_t(index)]; // the vector does not grow here
        self.differences = differences;
        if (self.inLeft && self.inRight)
            self.status = differences ? FolderEntry::Status::Different : FolderEntry::Status::Same;
        return self.inLeft && self.inRight ? differences : std::max(differences, 1);
    }
};

} // namespace

QString FolderComparison::relativePath(int index) const
{
    QStringList parts;
    for (int i = index; i > 0; i = entries[size_t(i)].parent)
        parts.prepend(entries[size_t(i)].name);
    return parts.join(QLatin1Char('/'));
}

QString FolderComparison::leftPath(int index) const
{
    const QString relative = relativePath(index);
    return relative.isEmpty() ? left : QDir(left).filePath(relative);
}

QString FolderComparison::rightPath(int index) const
{
    const QString relative = relativePath(index);
    return relative.isEmpty() ? right : QDir(right).filePath(relative);
}

int FolderComparison::fileCount(FolderEntry::Status status) const
{
    return int(std::count_if(entries.begin(), entries.end(),
                             [&](const FolderEntry &entry) { return !entry.folder && entry.status == status; }));
}

bool sameFileContents(const QString &a, const QString &b, const std::atomic_bool &cancel, bool *error,
                      const std::function<void(qint64)> &read)
{
    if (error)
        *error = false;
    // Shared reading: a file that another program is writing is not blocked.
    QFile left(a);
    QFile right(b);
    if (!left.open(QIODevice::ReadOnly) || !right.open(QIODevice::ReadOnly)) {
        if (error)
            *error = true;
        return false;
    }
    if (left.size() != right.size())
        return false;
    QByteArray x(kBlock, Qt::Uninitialized);
    QByteArray y(kBlock, Qt::Uninitialized);
    while (!cancel) {
        const qint64 n = left.read(x.data(), kBlock);
        const qint64 m = right.read(y.data(), kBlock);
        if (n < 0 || m < 0) {
            if (error)
                *error = true;
            return false;
        }
        if (n != m || std::memcmp(x.constData(), y.constData(), size_t(n)) != 0)
            return false;
        if (read)
            read(n);
        if (n < kBlock)
            return true;
    }
    return false;
}

FolderComparison compareFolders(const QString &left, const QString &right, const FolderCompareOptions &options,
                                const std::atomic_bool &cancel, const FolderCompareProgress &progress)
{
    FolderComparison result;
    result.left = QDir(left).absolutePath();
    result.right = QDir(right).absolutePath();
    FolderEntry root;
    root.folder = true;
    root.inLeft = QFileInfo(left).isDir();
    root.inRight = QFileInfo(right).isDir();
    result.entries.push_back(root);

    Scan scan{result, cancel, {}, {}, 0};
    for (const QString &pattern : options.skipFolders)
        if (!pattern.trimmed().isEmpty())
            scan.skip << QRegularExpression(QRegularExpression::wildcardToRegularExpression(pattern.trimmed()),
                                            QRegularExpression::CaseInsensitiveOption);
    if (progress)
        progress(0, 0);
    scan.folder(0, root.inLeft ? result.left : QString(), root.inRight ? result.right : QString());

    // The contents of files of the same size.
    qint64 done = 0;
    for (const int index : scan.pairs) {
        if (cancel)
            break;
        FolderEntry &entry = result.entries[size_t(index)];
        if (!options.compareContents) {
            if (entry.leftModified / 1000 != entry.rightModified / 1000) // file systems keep seconds or 2 s steps
                entry.status = std::abs(entry.leftModified - entry.rightModified) <= 2000 ? FolderEntry::Status::Same
                                                                                       : FolderEntry::Status::Different;
            continue;
        }
        bool error = false;
        const bool same = sameFileContents(result.leftPath(index), result.rightPath(index), cancel, &error, [&](qint64 bytes) {
            done += bytes;
            if (progress)
                progress(done, scan.pairBytes);
        });
        entry.status = error ? FolderEntry::Status::Error : same ? FolderEntry::Status::Same : FolderEntry::Status::Different;
    }
    result.cancelled = cancel;
    scan.summarize(0);
    return result;
}

} // namespace wplus

namespace wplus {

FolderCopyPlan planFolderCopy(const FolderComparison &comparison, const std::vector<int> &entries, FolderSide from)
{
    FolderCopyPlan plan;
    const bool left = from == FolderSide::Left;
    std::vector<char> seen(comparison.entries.size(), 0);
    std::function<void(int)> add = [&](int index) {
        if (index <= 0 || size_t(index) >= comparison.entries.size() || seen[size_t(index)])
            return;
        seen[size_t(index)] = 1;
        const FolderEntry &entry = comparison.entries[size_t(index)];
        if (!(left ? entry.inLeft : entry.inRight))
            return; // nothing to copy from that side
        if (entry.folder) {
            if (!(left ? entry.inRight : entry.inLeft))
                plan.folders.push_back(index);
            for (const int child : entry.children)
                add(child);
            return;
        }
        plan.files.push_back(index);
        plan.bytes += std::max<qint64>(0, left ? entry.leftSize : entry.rightSize);
        if (left ? entry.inRight : entry.inLeft)
            ++plan.replaced;
    };
    for (const int index : entries)
        add(index);
    return plan;
}

namespace {

// Copies `source` over `target` through a temporary file beside it; false with *reason set.
bool copyFile(const QString &source, const QString &target, const std::atomic_bool &cancel, QString *reason,
              const std::function<void(qint64)> &read)
{
    QFile in(source);
    if (!in.open(QIODevice::ReadOnly)) {
        *reason = in.errorString();
        return false;
    }
    const QString part = target + QStringLiteral(".wplus-part");
    QFile out(part);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        *reason = out.errorString();
        return false;
    }
    QByteArray block;
    while (!in.atEnd()) {
        if (cancel) {
            out.close();
            out.remove();
            return false;
        }
        block = in.read(kBlock);
        if (block.isEmpty() && in.error() != QFileDevice::NoError) {
            *reason = in.errorString();
            out.close();
            out.remove();
            return false;
        }
        if (out.write(block) != block.size()) {
            *reason = out.errorString();
            out.close();
            out.remove();
            return false;
        }
        if (read)
            read(block.size());
    }
    const QDateTime modified = in.fileTime(QFileDevice::FileModificationTime);
    out.close();
    if (out.error() != QFileDevice::NoError) {
        *reason = out.errorString();
        out.remove();
        return false;
    }
    if (QFileInfo::exists(target) && !QFile::remove(target)) {
        *reason = QCoreApplication::translate("FolderCompare", "the old file cannot be replaced");
        QFile::remove(part);
        return false;
    }
    if (!QFile::rename(part, target)) {
        *reason = QCoreApplication::translate("FolderCompare", "the copy cannot be renamed");
        QFile::remove(part);
        return false;
    }
    QFile done(target);
    if (done.open(QIODevice::ReadWrite)) // the time of the source, so size and time match
        done.setFileTime(modified, QFileDevice::FileModificationTime);
    return true;
}

} // namespace

FolderCopyResult copyFolderEntries(const FolderComparison &comparison, const FolderCopyPlan &plan, FolderSide from,
                                   const std::atomic_bool &cancel, const FolderCompareProgress &progress)
{
    FolderCopyResult result;
    const bool left = from == FolderSide::Left;
    const auto source = [&](int index) { return left ? comparison.leftPath(index) : comparison.rightPath(index); };
    const auto target = [&](int index) { return left ? comparison.rightPath(index) : comparison.leftPath(index); };
    const QString targetRoot = left ? comparison.right : comparison.left;
    if (!QFileInfo(targetRoot).isDir() && !QDir().mkpath(targetRoot)) {
        result.failed << QDir::toNativeSeparators(targetRoot) + QCoreApplication::translate("FolderCompare", ": the folder cannot be made");
        return result;
    }
    for (const int index : plan.folders) {
        if (!QDir().mkpath(target(index)))
            result.failed << QDir::toNativeSeparators(target(index)) + QCoreApplication::translate("FolderCompare", ": the folder cannot be made");
    }
    qint64 done = 0;
    for (const int index : plan.files) {
        if (cancel) {
            result.cancelled = true;
            break;
        }
        const QString to = target(index);
        QDir().mkpath(QFileInfo(to).absolutePath());
        QString reason;
        if (copyFile(source(index), to, cancel, &reason, [&](qint64 bytes) {
                done += bytes;
                if (progress)
                    progress(done, plan.bytes);
            })) {
            ++result.copied;
            result.written << to;
        } else if (cancel) {
            result.cancelled = true;
            break;
        } else {
            result.failed << QDir::toNativeSeparators(to) + QStringLiteral(": ") + reason;
        }
    }
    return result;
}

} // namespace wplus
