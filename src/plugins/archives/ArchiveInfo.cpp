#include "ArchiveInfo.h"

#include "ArchiveData.h"
#include "ExternalTools.h"

#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLocale>
#include <QSet>
#include <QVBoxLayout>

namespace wplus::archives {

namespace {

QString tr(const char *text, const char *disambiguation = nullptr, int n = -1)
{
    return QCoreApplication::translate("wplus::archives", text, disambiguation, n);
}

QString bytesText(qint64 bytes)
{
    if (bytes < 0)
        return tr("unknown");
    const QString exact = tr("%L1 bytes").arg(bytes);
    return bytes < 1024 ? exact : QStringLiteral("%1 (%2)").arg(QLocale().formattedDataSize(bytes, 1, QLocale::DataSizeTraditionalFormat), exact);
}

// How much smaller the packed bytes are.
QString ratioText(qint64 size, qint64 packed)
{
    if (size <= 0 || packed < 0)
        return {};
    const double percent = double(packed) * 100.0 / double(size);
    if (packed >= size)
        return tr("%1 % of the original size (not smaller)").arg(QLocale().toString(percent, 'f', 1));
    return tr("%1 % of the original size, %2 % saved").arg(QLocale().toString(percent, 'f', 1), QLocale().toString(100.0 - percent, 'f', 1));
}

// The files and folders below `prefix` ("" for all); folders only seen in paths count too.
struct Contents
{
    int files = 0;
    qint64 size = 0;   // -1 once one is unknown
    qint64 packed = 0;
    QSet<QString> folders;
};

QString contentsText(const Contents &c)
{
    return tr("%n file(s)", nullptr, c.files) + QStringLiteral(", ") + tr("%n folder(s)", nullptr, int(c.folders.size()));
}

Contents contentsOf(const ArchiveListing &listing, const QString &prefix)
{
    Contents c;
    for (const ArchiveEntry &e : listing.entries) {
        if (!e.path.startsWith(prefix))
            continue;
        const QString inside = e.path.mid(prefix.size());
        for (qsizetype slash = inside.indexOf(QLatin1Char('/')); slash > 0; slash = inside.indexOf(QLatin1Char('/'), slash + 1))
            c.folders.insert(inside.left(slash));
        if (e.directory) {
            c.folders.insert(inside);
            continue;
        }
        ++c.files;
        c.size = c.size < 0 || e.size < 0 ? -1 : c.size + e.size;
        c.packed = c.packed < 0 || e.packedSize < 0 ? -1 : c.packed + e.packedSize;
    }
    return c;
}

QString offsetText(qint64 offset)
{
    return QStringLiteral("0x%1 (%L2)").arg(QString::number(offset, 16).toUpper()).arg(offset);
}

} // namespace

std::vector<InfoRow> entryInformation(const ArchiveListing &listing, int index, const QString &folderPath,
                                      const std::vector<ExternalTool> &tools)
{
    std::vector<InfoRow> rows;
    const ArchiveEntry *entry = index >= 0 && index < int(listing.entries.size()) ? &listing.entries[size_t(index)] : nullptr;
    const QString path = entry ? entry->path : folderPath;
    rows.push_back({tr("Name"), path.section(QLatin1Char('/'), -1)});
    rows.push_back({tr("Path in the archive"), path});
    if (!entry || entry->directory) { // a folder: what it holds
        const Contents contents = contentsOf(listing, path + QLatin1Char('/'));
        rows.push_back({tr("Type"), tr("Folder")});
        rows.push_back({tr("Contains"), contentsText(contents)});
        rows.push_back({tr("Size"), bytesText(contents.size)});
        if (contents.packed >= 0) {
            rows.push_back({tr("Packed size"), bytesText(contents.packed)});
            if (const QString ratio = ratioText(contents.size, contents.packed); !ratio.isEmpty())
                rows.push_back({tr("Compression"), ratio});
        }
        if (entry && entry->modified.isValid())
            rows.push_back({tr("Modified"), QLocale().toString(entry->modified, QLocale::LongFormat)});
        return rows;
    }
    rows.push_back({tr("Type"), entry->link.isEmpty() ? tr("File") : tr("Link")});
    if (!entry->link.isEmpty())
        rows.push_back({tr("Link target"), entry->link});
    rows.push_back({tr("Size"), bytesText(entry->size)});
    // Packed: its own data, or a stream it shares with other files (solid).
    int sharing = 0;
    if (entry->data >= 0)
        for (const ArchiveEntry &e : listing.entries)
            sharing += e.data == entry->data && !e.directory ? 1 : 0;
    const PackedData *data = entry->data >= 0 && entry->data < int(listing.data.size()) ? &listing.data[size_t(entry->data)] : nullptr;
    if (entry->packedSize >= 0) {
        rows.push_back({tr("Packed size"), bytesText(entry->packedSize)});
        if (const QString ratio = ratioText(entry->size, entry->packedSize); !ratio.isEmpty())
            rows.push_back({tr("Compression"), ratio});
    } else if (sharing > 1 && data && data->size >= 0) {
        rows.push_back({tr("Packed size"), tr("packed together with %n other file(s): %1", nullptr, sharing - 1).arg(bytesText(data->size))});
    } else {
        rows.push_back({tr("Packed size"), tr("unknown")});
    }
    rows.push_back({tr("Method"), entry->method.isEmpty() ? tr("unknown") : entry->method});
    if (sharing > 1)
        rows.push_back({tr("Solid"), tr("Yes: unpacking it unpacks the files before it in the same stream")});
    rows.push_back({tr("Encrypted"), entry->encrypted ? tr("Yes") : tr("No")});
    if (entry->modified.isValid())
        rows.push_back({tr("Modified"), QLocale().toString(entry->modified, QLocale::LongFormat)});
    if (entry->hasCrc && entry->crc16)
        rows.push_back({tr("CRC-16"), QStringLiteral("%1").arg(entry->crc, 4, 16, QLatin1Char('0')).toUpper()});
    else if (entry->hasCrc)
        rows.push_back({tr("CRC-32"), QStringLiteral("%1").arg(entry->crc, 8, 16, QLatin1Char('0')).toUpper()});
    if (entry->offset >= 0)
        rows.push_back({tr("Header at offset"), offsetText(entry->offset)});
    if (data && data->offset >= 0 && data->inside < 0 && !data->zipHeader && sharing <= 1 && entry->offset >= 0)
        rows.push_back({tr("Data at offset"), offsetText(data->offset)});
    const QString why = whyNotUnpacked(listing, index);
    QString unpack = why.isEmpty() ? tr("Yes") : why;
    if (!why.isEmpty() && mayUnpackExternally(listing, index)) {
        QStringList usable;
        for (const ExternalTool &tool : toolsFor(tools, listing, index))
            usable << toolName(tool.kind);
        unpack = !usable.isEmpty() ? tr("With %1 (%2)").arg(usable.join(QStringLiteral(", ")), why)
                                   : tr("No: %1 With one of these programs installed it can be: %2.")
                                         .arg(why, toolNamesFor(listing.kind).join(QStringLiteral(", ")));
    }
    rows.push_back({tr("Can be opened"), unpack});
    return rows;
}

std::vector<InfoRow> archiveInformation(const ArchiveListing &listing, const ArchiveFacts &facts)
{
    std::vector<InfoRow> rows;
    rows.push_back({tr("File"), facts.name});
    rows.push_back({tr("Format"), kindName(listing.kind)});
    rows.push_back({tr("Archive size"), bytesText(facts.size)});
    const Contents contents = contentsOf(listing, {});
    const qint64 size = contents.size;
    rows.push_back({tr("Contains"), contentsText(contents)});
    rows.push_back({tr("Unpacked size"), bytesText(size)});
    if (contents.packed >= 0)
        rows.push_back({tr("Packed size"), bytesText(contents.packed)});
    if (const QString ratio = ratioText(size, facts.size); !ratio.isEmpty() && size > 0)
        rows.push_back({tr("Compression"), tr("The archive is %1").arg(ratio)});
    if (!listing.note.isEmpty())
        rows.push_back({tr("Note"), listing.note});
    if (!listing.error.isEmpty())
        rows.push_back({tr("Error"), listing.error});
    return rows;
}

ArchiveInfoDialog::ArchiveInfoDialog(const QString &title, const std::vector<InfoRow> &entry, const std::vector<InfoRow> &archive,
                                     QWidget *parent)
    : QDialog(parent)
{
    setObjectName(QStringLiteral("archiveInformation"));
    setWindowTitle(title);
    setAttribute(Qt::WA_DeleteOnClose);
    auto *layout = new QVBoxLayout(this);
    const auto group = [&](const QString &heading, const std::vector<InfoRow> &rows) {
        auto *box = new QGroupBox(heading, this);
        auto *form = new QFormLayout(box);
        for (const InfoRow &row : rows) {
            auto *value = new QLabel(row.value, box);
            value->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
            value->setWordWrap(true);
            value->setTextFormat(Qt::PlainText);
            form->addRow(row.label + QLatin1Char(':'), value);
        }
        layout->addWidget(box);
    };
    group(QCoreApplication::translate("wplus::archives", "Entry"), entry);
    group(QCoreApplication::translate("wplus::archives", "Archive"), archive);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);
    layout->addWidget(buttons);
    resize(520, sizeHint().height());
}

} // namespace wplus::archives
