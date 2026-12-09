#include "ArchiveExtract.h"

#include "ExternalTools.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QSaveFile>
#include <QSet>

#include <map>

namespace wplus::archives {

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("wplus::archives", text);
}

// Sets the modification time a file had in the archive.
void setModified(const QString &path, const QDateTime &modified)
{
    if (!modified.isValid())
        return;
    QFile file(path);
    if (file.open(QIODevice::ReadWrite | QIODevice::ExistingOnly))
        file.setFileTime(modified, QFileDevice::FileModificationTime);
}

} // namespace

QString safeRelativePath(const QString &archivePath)
{
    static const QSet<QString> kReserved = {"CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6",
                                            "COM7", "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6",
                                            "LPT7", "LPT8", "LPT9"};
    QStringList parts;
    QString normalized = archivePath;
    normalized.replace(QLatin1Char('\\'), QLatin1Char('/'));
    for (QString part : normalized.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
        if (part == QLatin1String(".") || part == QLatin1String(".."))
            continue;
        for (QChar &c : part)
            if (c.unicode() < 0x20 || QStringView(u"<>:\"|?*").contains(c))
                c = QLatin1Char('_');
        while (part.endsWith(QLatin1Char('.')) || part.endsWith(QLatin1Char(' ')))
            part.chop(1);
        if (part.isEmpty())
            part = QStringLiteral("_");
        if (kReserved.contains(part.section(QLatin1Char('.'), 0, 0).toUpper()))
            part.prepend(QLatin1Char('_'));
        parts << part;
    }
    return parts.join(QLatin1Char('/'));
}

ExtractResult extractFiles(const ExtractJob &job, const std::atomic_bool &cancelled, const std::function<void(qint64)> &progress)
{
    ExtractResult result;
    const ArchiveListing &listing = *job.listing;
    std::vector<int> files;
    QHash<int, QString> targetOf;
    for (const auto &[entry, target] : job.targets) {
        if (entry < 0 || entry >= int(listing.entries.size()))
            continue;
        if (listing.entries[size_t(entry)].directory) {
            if (!QDir().mkpath(target))
                result.errors << listing.entries[size_t(entry)].path + QStringLiteral(": ") + tr("The folder could not be made.");
            continue;
        }
        files.push_back(entry);
        targetOf.insert(entry, target);
    }
    std::map<int, std::unique_ptr<QSaveFile>> open;
    std::vector<int> forTools;
    qint64 base = 0; // bytes written by earlier steps
    const auto finish = [&](int entry, const QString &error) {
        const ArchiveEntry &e = listing.entries[size_t(entry)];
        std::unique_ptr<QSaveFile> file = open.count(entry) ? std::move(open[entry]) : nullptr;
        open.erase(entry);
        if (error.isEmpty() && file && file->commit()) {
            setModified(targetOf.value(entry), e.modified);
            result.written.emplace_back(entry, targetOf.value(entry));
            return;
        }
        if (file)
            file->cancelWriting();
        if (error.isEmpty())
            result.errors << e.path + QStringLiteral(": ") + tr("The file could not be written.");
        else if (cancelled)
            result.cancelled = true;
        else if (!job.archivePath.isEmpty() && !toolsFor(job.tools, listing, entry).empty())
            forTools.push_back(entry);
        else
            result.errors << e.path + QStringLiteral(": ") + error;
    };
    unpackEntries(
        listing, files, job.read, job.fileSize,
        [&](int entry) -> Sink {
            const QString target = targetOf.value(entry);
            QDir().mkpath(QFileInfo(target).absolutePath());
            auto file = std::make_unique<QSaveFile>(target);
            file->setDirectWriteFallback(true);
            if (!file->open(QIODevice::WriteOnly))
                return nullptr;
            QSaveFile *raw = file.get();
            open[entry] = std::move(file);
            return [raw](const char *bytes, qint64 length) { return raw->write(bytes, length) == length; };
        },
        [&](int entry, const QString &error) {
            QString why = error;
            if (why.isEmpty() && !open.count(entry))
                why = tr("The file could not be written.");
            finish(entry, why);
        },
        cancelled, [&](qint64 done) {
            if (progress)
                progress(base + done);
        });
    // What our decoders cannot unpack: through the installed programs, one file at a time; the
    // next program when one fails.
    for (const int entry : forTools) {
        const ArchiveEntry &e = listing.entries[size_t(entry)];
        if (cancelled) {
            result.cancelled = true;
            break;
        }
        const QString target = targetOf.value(entry);
        QDir().mkpath(QFileInfo(target).absolutePath());
        QStringList errors;
        qint64 written = 0;
        bool done = false;
        for (const ExternalTool &tool : toolsFor(job.tools, listing, entry)) {
            if (cancelled)
                break;
            QSaveFile file(target);
            file.setDirectWriteFallback(true);
            if (!file.open(QIODevice::WriteOnly)) {
                errors << tr("The file could not be written.");
                break;
            }
            written = 0;
            QString error;
            bool ok = unpackWithTool(
                tool, job.archivePath, e.path,
                [&](const char *bytes, qint64 length) {
                    written += length;
                    if (progress)
                        progress(base + written);
                    return file.write(bytes, length) == length;
                },
                cancelled, error);
            if (ok && e.size >= 0 && written != e.size) {
                ok = false;
                error = tr("%1 did not find the file in the archive.").arg(toolName(tool.kind));
            }
            if (ok && file.commit()) {
                done = true;
                break;
            }
            file.cancelWriting();
            errors << (error.isEmpty() ? tr("The file could not be written.") : error);
        }
        if (done) {
            setModified(target, e.modified);
            result.written.emplace_back(entry, target);
        } else if (cancelled) {
            result.cancelled = true;
        } else {
            result.errors << e.path + QStringLiteral(": ") + errors.join(QLatin1Char(' '));
        }
        base += written;
    }
    if (cancelled)
        result.cancelled = true;
    return result;
}

} // namespace wplus::archives
