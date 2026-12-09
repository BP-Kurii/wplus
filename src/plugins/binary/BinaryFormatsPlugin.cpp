#include "BinaryFormats.h"
#include "../SimpleSettingsPage.h"

#include <algorithm>

#include <QAction>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QApplication>
#include <QFile>
#include <QFileInfo>
#include <QInputDialog>
#include <QJsonDocument>
#include <QMessageBox>
#include <QStandardPaths>
#include <QUrl>

#include <map>

namespace wplus::binary {

BinaryFormatsPlugin::BinaryFormatsPlugin() = default;
BinaryFormatsPlugin::~BinaryFormatsPlugin() = default;

QString BinaryFormatsPlugin::name() const
{
    return tr("Binary Formats");
}

QString BinaryFormatsPlugin::description() const
{
    return tr("Colors the sections of binary files: programs (EXE/DLL with resources and .NET, ELF, Mach-O, Java, WebAssembly), "
              "archives (ZIP, GZIP, TAR, 7z, RAR, CAB, XZ), images, audio and video (JPEG, PNG, TIFF, WebP, MP4, MKV, FLAC, MP3 ...), "
              "documents and data (PDF, SQLite, Office, fonts, Parquet, MessagePack ...), Windows files (registry, event logs, "
              "dumps, ISO, VHD) and games (Unreal, Unity, Godot, Valve, Minecraft); more formats can be described in JSON files.");
}

QString BinaryFormatsPlugin::userFolder() const
{
    return m_host ? m_host->dataDirectory() + QStringLiteral("/binary-formats") : QString();
}

std::vector<std::unique_ptr<DescribedFormat>> BinaryFormatsPlugin::loadDescriptions(const QString &folder, QStringList *errors)
{
    std::map<QString, std::unique_ptr<DescribedFormat>> byId; // later files replace earlier ones with the same id
    const auto load = [&](const QString &directory) {
        const QDir dir(directory);
        for (const QString &name : dir.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name)) {
            QFile file(dir.filePath(name));
            if (!file.open(QIODevice::ReadOnly))
                continue;
            QString error;
            auto format = DescribedFormat::fromJson(file.readAll(), &error);
            if (!format) {
                if (errors)
                    *errors << QStringLiteral("%1: %2").arg(QDir::toNativeSeparators(file.fileName()), error);
                continue;
            }
            format->setSource(file.fileName());
            byId[format->formatId()] = std::move(format);
        }
    };
    load(QStringLiteral(":/binary-formats"));
    if (!folder.isEmpty())
        load(folder);
    std::vector<std::unique_ptr<DescribedFormat>> formats;
    for (auto &[id, format] : byId)
        formats.push_back(std::move(format));
    return formats;
}

void BinaryFormatsPlugin::loadProfiles(const std::vector<std::unique_ptr<DescribedFormat>> &formats, const QString &folder,
                                       QStringList *errors)
{
    for (const auto &format : formats) {
        if (format->profileIds().isEmpty())
            continue;
        std::vector<FormatProfile> profiles;
        const QDir dir(folder + QStringLiteral("/profiles/") + format->formatId());
        for (const QString &name : dir.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name)) {
            QFile file(dir.filePath(name));
            if (!file.open(QIODevice::ReadOnly))
                continue;
            QString error;
            std::optional<FormatProfile> profile = DescribedFormat::profileFromJson(file.readAll(), &error);
            if (!profile) {
                if (errors)
                    *errors << QStringLiteral("%1: %2").arg(QDir::toNativeSeparators(file.fileName()), error);
                continue;
            }
            profile->file = file.fileName();
            if (profile->name.isEmpty())
                profile->name = QFileInfo(name).completeBaseName();
            profiles.push_back(std::move(*profile));
        }
        format->setProfiles(std::move(profiles));
    }
}

bool BinaryFormatsPlugin::saveLabel(const DescribedFormat &format, const DescribedFormat::PartName &part, const QString &label,
                                    const QString &folder, QString *error)
{
    const QString profiles = folder + QStringLiteral("/profiles/") + format.formatId();
    QJsonObject json;
    QString path;
    if (part.profile && QFileInfo(part.profile->file).absolutePath() == QFileInfo(profiles).absoluteFilePath()) {
        json = part.profile->json;
        path = part.profile->file;
    } else {
        // A new profile for this game, recognized by its ids (e.g. the save game class).
        QJsonObject match;
        QString name;
        for (auto it = part.ids.begin(); it != part.ids.end(); ++it) {
            QString pattern = it.value();
            pattern.replace(QRegularExpression(QStringLiteral("[*?\\[\\]]")), QStringLiteral("?")); // wildcards stand for themselves
            match.insert(it.key(), pattern);
            name = name.isEmpty() ? it.value() : name;
        }
        if (match.isEmpty()) {
            *error = tr("The file does not tell which game it belongs to.");
            return false;
        }
        QString base = name.section(QLatin1Char('/'), -1).section(QLatin1Char('.'), -1);
        base.replace(QRegularExpression(QStringLiteral("[^\\w-]+")), QStringLiteral("_"));
        if (base.isEmpty())
            base = QStringLiteral("game");
        path = profiles + QLatin1Char('/') + base + QStringLiteral(".json");
        for (int n = 2; QFileInfo::exists(path); ++n)
            path = profiles + QLatin1Char('/') + base + QStringLiteral("-%1.json").arg(n);
        json.insert(QStringLiteral("name"), name);
        json.insert(QStringLiteral("match"), match);
    }
    QJsonObject labels = json.value(QLatin1String("labels")).toObject();
    if (label.trimmed().isEmpty()) {
        labels.remove(part.path);
        if (labels.value(part.key).toString() == part.label) // the name came from the plain key
            labels.remove(part.key);
    } else {
        labels.insert(part.path, label.trimmed());
    }
    json.insert(QStringLiteral("labels"), labels);
    QDir().mkpath(profiles);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(QJsonDocument(json).toJson(QJsonDocument::Indented)) < 0) {
        *error = tr("%1 cannot be written.").arg(QDir::toNativeSeparators(path));
        return false;
    }
    return true;
}

const DescribedFormat *BinaryFormatsPlugin::activeFormat() const
{
    EditorAccess *editor = m_host ? m_host->activeEditor() : nullptr;
    if (!editor)
        return nullptr;
    const QByteArray head = editor->textReader()(0, 4096);
    const QString name = QFileInfo(editor->filePath().isEmpty() ? editor->displayName() : editor->filePath()).fileName();
    const DescribedFormat *best = nullptr;
    int bestScore = 0;
    for (const auto &format : m_described) {
        if (m_disabled.contains(format->formatId()))
            continue;
        if (const int score = format->detect(name, head); score > bestScore) {
            bestScore = score;
            best = format.get();
        }
    }
    return best;
}

void BinaryFormatsPlugin::entries(const ContextMenuRequest &, std::vector<ContextMenuEntry> &entries)
{
    const DescribedFormat *format = activeFormat();
    if (!format || format->profileIds().isEmpty())
        return;
    ContextMenuEntry entry;
    entry.id = QStringLiteral("nameValue");
    entry.text = tr("&Name This Value for the Game...");
    entries.push_back(entry);
}

void BinaryFormatsPlugin::run(const ContextMenuRequest &request, const QString &id)
{
    const DescribedFormat *format = activeFormat();
    EditorAccess *editor = m_host ? m_host->activeEditor() : nullptr;
    if (id != QLatin1String("nameValue") || !format || !editor)
        return;
    const std::atomic_bool cancelled = false;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const auto part = format->partNameAt(editor->size(), editor->textReader(), cancelled, request.offset);
    QApplication::restoreOverrideCursor();
    if (!part) {
        m_host->showStatusMessage(tr("There is no value here that a game profile can name."), 5000);
        return;
    }
    const QString game = part->profile ? part->profile->name : part->ids.isEmpty() ? QString() : part->ids.first();
    bool ok = false;
    const QString label = QInputDialog::getText(QApplication::activeWindow(), tr("Name This Value"),
                                                tr("A name for \"%1\" in the profile of %2 (empty: no name):").arg(part->path, game),
                                                QLineEdit::Normal, part->label, &ok);
    if (!ok || label.trimmed() == part->label)
        return;
    QString error;
    if (!saveLabel(*format, *part, label, userFolder(), &error)) {
        QMessageBox::warning(QApplication::activeWindow(), tr("Name This Value"), error);
        return;
    }
    reload(); // the formats with the changed profile: the open files are analyzed again
}

void BinaryFormatsPlugin::initialize(PluginHost &host)
{
    m_host = &host;
    host.addContextMenuProvider(this);
    m_disabled = host.value(QStringLiteral("disabled")).toStringList();
    reload(); // with JPEG and PE
    const QStringList menu{tr("Binary Formats")};
    connect(host.addMenuAction(menu, tr("&Reload Format Descriptions"), QStringLiteral("reload")), &QAction::triggered, this, &BinaryFormatsPlugin::reload);
    connect(host.addMenuAction(menu, tr("Open the &Folder of Format Descriptions"), QStringLiteral("openFolder")), &QAction::triggered, this, [this] {
        QDir().mkpath(userFolder());
        QDesktopServices::openUrl(QUrl::fromLocalFile(userFolder()));
    });
}

void BinaryFormatsPlugin::reload()
{
    if (!m_host)
        return;
    registerFormats(false);
    QStringList errors;
    m_described = loadDescriptions(userFolder(), &errors);
    loadProfiles(m_described, userFolder(), &errors);
    registerFormats(true);
    if (!errors.isEmpty()) {
        ProgressReporter *report = m_host->beginProgress(tr("Format descriptions"));
        report->fail(tr("Some format descriptions could not be read:\n%1").arg(errors.join(QLatin1Char('\n'))));
    }
}

void BinaryFormatsPlugin::shutdown()
{
    if (!m_host)
        return;
    m_host->removeContextMenuProvider(this);
    registerFormats(false);
    m_described.clear();
}

void BinaryFormatsPlugin::registerFormats(bool add)
{
    std::vector<BinaryFormat *> all{&m_jpeg, &m_pe};
    for (const auto &format : m_described)
        all.push_back(format.get());
    for (BinaryFormat *format : all) {
        if (!add)
            m_host->removeBinaryFormat(format);
        else if (!m_disabled.contains(format->formatId()))
            m_host->addBinaryFormat(format);
    }
}

void BinaryFormatsPlugin::setDisabled(const QStringList &ids)
{
    QStringList sorted = ids;
    sorted.sort();
    if (sorted == m_disabled)
        return;
    if (m_host)
        registerFormats(false);
    m_disabled = sorted;
    if (m_host) {
        m_host->setValue(QStringLiteral("disabled"), m_disabled);
        registerFormats(true);
    }
}

PluginSettingsPage *BinaryFormatsPlugin::createSettingsPage(QWidget *parent)
{
    std::vector<ListedEntry> entries{{m_jpeg.formatId(), m_jpeg.formatName(), QStringLiteral("jpg, jpeg")},
                                     {m_pe.formatId(), m_pe.formatName(), QStringLiteral("exe, dll, sys, ocx, efi, scr, cpl")}};
    for (const auto &format : m_described) {
        QString detail = format->extensions().join(QStringLiteral(", "));
        if (!format->source().startsWith(QLatin1Char(':')))
            detail += (detail.isEmpty() ? QString() : QStringLiteral("  ·  ")) + tr("own description: %1").arg(QDir::toNativeSeparators(format->source()));
        entries.push_back({format->formatId(), format->formatName(), detail});
    }
    std::sort(entries.begin(), entries.end(), [](const ListedEntry &a, const ListedEntry &b) {
        return QString::localeAwareCompare(a.name, b.name) < 0;
    });
    return makeEntryListPage(parent,
                             tr("Formats switched off are not recognized: the hex view shows their files without sections. "
                                "Your own descriptions (JSON files) in the folder below add formats or replace built-in ones."),
                             entries, QSet<QString>(m_disabled.begin(), m_disabled.end()), tr("Open the Folder of Own Descriptions"),
                             [this] {
                                 QDir().mkpath(userFolder());
                                 QDesktopServices::openUrl(QUrl::fromLocalFile(userFolder()));
                             },
                             [this](const QStringList &off) { setDisabled(off); });
}

} // namespace wplus::binary
