#include "SessionStore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include <algorithm>

namespace wplus {

namespace {

constexpr int kFormatVersion = 1;
constexpr qint64 kChunk = 4 * 1024 * 1024;

QString sessionFile(const QString &directory)
{
    return directory + QStringLiteral("/session.json");
}

} // namespace

SessionStore::SessionStore(const QString &directory)
    : m_directory(directory)
{
}

QString SessionStore::backupPath(const QString &id) const
{
    return m_directory + QStringLiteral("/backup/") + id + QStringLiteral(".bak");
}

Session SessionStore::load() const
{
    Session session;
    QFile file(sessionFile(m_directory));
    if (!file.open(QIODevice::ReadOnly))
        return session;
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    if (root.value(QStringLiteral("version")).toInt() != kFormatVersion)
        return session;
    for (const QJsonValue &value : root.value(QStringLiteral("tabs")).toArray()) {
        const QJsonObject object = value.toObject();
        SessionTab tab;
        tab.id = object.value(QStringLiteral("id")).toString();
        tab.path = object.value(QStringLiteral("path")).toString();
        tab.untitledName = object.value(QStringLiteral("untitledName")).toString();
        tab.modified = object.value(QStringLiteral("modified")).toBool();
        tab.hasBackup = object.value(QStringLiteral("hasBackup")).toBool();
        tab.encoding = object.value(QStringLiteral("encoding")).toString();
        tab.crlf = object.value(QStringLiteral("crlf")).toBool();
        tab.cr = object.value(QStringLiteral("cr")).toBool();
        tab.readOnly = object.value(QStringLiteral("readOnly")).toBool();
        tab.follow = object.value(QStringLiteral("follow")).toBool();
        tab.logFilter = object.value(QStringLiteral("logFilter")).toBool();
        tab.logLevels = object.value(QStringLiteral("logLevels")).toInt();
        tab.logText = object.value(QStringLiteral("logText")).toString();
        tab.logStatistics = object.value(QStringLiteral("logStatistics")).toBool();
        tab.logSevereOnly = object.value(QStringLiteral("logSevereOnly")).toBool(true);
        tab.caret = object.value(QStringLiteral("caret")).toInteger();
        tab.anchor = object.value(QStringLiteral("anchor")).toInteger();
        tab.firstLine = object.value(QStringLiteral("firstLine")).toInteger();
        tab.view = object.value(QStringLiteral("view")).toString();
        tab.graphic = object.value(QStringLiteral("graphic")).toString();
        tab.pinned = object.value(QStringLiteral("pinned")).toBool();
        tab.format = object.value(QStringLiteral("format")).toString();
        tab.remote = object.value(QStringLiteral("remote")).toString();
        for (const QJsonValue &bookmark : object.value(QStringLiteral("bookmarks")).toArray())
            tab.bookmarks.push_back(bookmark.toInteger());
        for (const QJsonValue &entry : object.value(QStringLiteral("highlights")).toArray()) {
            const QJsonArray range = entry.toArray(); // [start, end, style]
            if (range.size() == 3)
                tab.highlights.push_back({range[0].toInteger(), range[1].toInteger(), range[2].toInt()});
        }
        tab.split = object.value(QStringLiteral("split")).toBool();
        tab.secondCaret = object.value(QStringLiteral("secondCaret")).toInteger();
        tab.secondAnchor = object.value(QStringLiteral("secondAnchor")).toInteger();
        tab.secondFirstLine = object.value(QStringLiteral("secondFirstLine")).toInteger();
        tab.indentation = object.value(QStringLiteral("indentation")).toString();
        tab.csvHeader = object.value(QStringLiteral("csvHeader")).toInt(-1);
        tab.csvTable = object.value(QStringLiteral("csvTable")).toBool();
        for (const QJsonValue &entry : object.value(QStringLiteral("structures")).toArray()) {
            const QJsonObject item = entry.toObject();
            AppliedStructure structure;
            structure.file = item.value(QStringLiteral("file")).toString();
            structure.text = item.value(QStringLiteral("text")).toString();
            structure.type = item.value(QStringLiteral("type")).toString();
            structure.offset = item.value(QStringLiteral("offset")).toInteger();
            structure.bigEndian = item.value(QStringLiteral("bigEndian")).toBool();
            structure.aligned = item.value(QStringLiteral("aligned")).toBool();
            if (!structure.file.isEmpty() || !structure.text.isEmpty())
                tab.structures.push_back(structure);
        }
        tab.structuresDecided = object.value(QStringLiteral("structuresDecided")).toBool() || !tab.structures.empty();
        tab.fileSize = object.value(QStringLiteral("fileSize")).toInteger(-1);
        tab.fileModified = QDateTime::fromString(object.value(QStringLiteral("fileModified")).toString(), Qt::ISODateWithMs);
        // A tab without a file and without its backup has nothing to restore.
        if (tab.id.isEmpty() || (tab.path.isEmpty() && !tab.hasBackup))
            continue;
        if (tab.hasBackup && !QFile::exists(backupPath(tab.id)))
            tab.hasBackup = false;
        if (tab.path.isEmpty() && !tab.hasBackup)
            continue;
        session.tabs.push_back(tab);
    }
    session.active = std::clamp(root.value(QStringLiteral("active")).toInt(), -1, int(session.tabs.size()) - 1);
    const QJsonObject panels = root.value(QStringLiteral("panels")).toObject();
    session.outline = panels.value(QStringLiteral("outline")).toBool();
    session.folderTree = panels.value(QStringLiteral("folderTree")).toBool();
    session.folderRoot = panels.value(QStringLiteral("folderRoot")).toString();
    session.folderCompare = panels.value(QStringLiteral("folderCompare")).toBool();
    session.compareLeft = panels.value(QStringLiteral("compareLeft")).toString();
    session.compareRight = panels.value(QStringLiteral("compareRight")).toString();
    const auto jumps = [&](const QString &key) {
        std::vector<JumpPosition> list;
        for (const QJsonValue &entry : root.value(QStringLiteral("jumps")).toObject().value(key).toArray()) {
            const QJsonArray place = entry.toArray(); // [tab id, offset]
            if (place.size() == 2)
                list.push_back({place[0].toString(), place[1].toInteger()});
        }
        return list;
    };
    session.jumpsBack = jumps(QStringLiteral("back"));
    session.jumpsForward = jumps(QStringLiteral("forward"));
    return session;
}

bool SessionStore::save(const Session &session) const
{
    QJsonArray tabs;
    for (const SessionTab &tab : session.tabs) {
        QJsonArray bookmarks;
        for (const qint64 bookmark : tab.bookmarks)
            bookmarks.append(bookmark);
        QJsonArray highlights;
        for (const TextHighlight &h : tab.highlights)
            highlights.append(QJsonArray{h.start, h.end, h.style});
        QJsonArray structures;
        for (const AppliedStructure &structure : tab.structures)
            structures.append(QJsonObject{{QStringLiteral("file"), structure.file},
                                          {QStringLiteral("text"), structure.text},
                                          {QStringLiteral("type"), structure.type},
                                          {QStringLiteral("offset"), structure.offset},
                                          {QStringLiteral("bigEndian"), structure.bigEndian},
                                          {QStringLiteral("aligned"), structure.aligned}});
        tabs.append(QJsonObject{
            {QStringLiteral("bookmarks"), bookmarks},
            {QStringLiteral("highlights"), highlights},
            {QStringLiteral("id"), tab.id},
            {QStringLiteral("path"), tab.path},
            {QStringLiteral("untitledName"), tab.untitledName},
            {QStringLiteral("modified"), tab.modified},
            {QStringLiteral("hasBackup"), tab.hasBackup},
            {QStringLiteral("encoding"), tab.encoding},
            {QStringLiteral("crlf"), tab.crlf},
            {QStringLiteral("cr"), tab.cr},
            {QStringLiteral("readOnly"), tab.readOnly},
            {QStringLiteral("follow"), tab.follow},
            {QStringLiteral("logFilter"), tab.logFilter},
            {QStringLiteral("logLevels"), tab.logLevels},
            {QStringLiteral("logText"), tab.logText},
            {QStringLiteral("logStatistics"), tab.logStatistics},
            {QStringLiteral("logSevereOnly"), tab.logSevereOnly},
            {QStringLiteral("caret"), tab.caret},
            {QStringLiteral("anchor"), tab.anchor},
            {QStringLiteral("firstLine"), tab.firstLine},
            {QStringLiteral("view"), tab.view},
            {QStringLiteral("graphic"), tab.graphic},
            {QStringLiteral("pinned"), tab.pinned},
            {QStringLiteral("format"), tab.format},
            {QStringLiteral("remote"), tab.remote},
            {QStringLiteral("split"), tab.split},
            {QStringLiteral("secondCaret"), tab.secondCaret},
            {QStringLiteral("secondAnchor"), tab.secondAnchor},
            {QStringLiteral("secondFirstLine"), tab.secondFirstLine},
            {QStringLiteral("indentation"), tab.indentation},
            {QStringLiteral("csvHeader"), tab.csvHeader},
            {QStringLiteral("csvTable"), tab.csvTable},
            {QStringLiteral("structures"), structures},
            {QStringLiteral("structuresDecided"), tab.structuresDecided},
            {QStringLiteral("fileSize"), tab.fileSize},
            {QStringLiteral("fileModified"), tab.fileModified.toString(Qt::ISODateWithMs)},
        });
    }
    const auto jumps = [](const std::vector<JumpPosition> &list) {
        QJsonArray array;
        for (const JumpPosition &place : list)
            array.append(QJsonArray{place.tab, place.offset});
        return array;
    };
    const QJsonObject root{
        {QStringLiteral("version"), kFormatVersion},
        {QStringLiteral("active"), session.active},
        {QStringLiteral("tabs"), tabs},
        {QStringLiteral("panels"), QJsonObject{{QStringLiteral("outline"), session.outline},
                                               {QStringLiteral("folderTree"), session.folderTree},
                                               {QStringLiteral("folderRoot"), session.folderRoot},
                                               {QStringLiteral("folderCompare"), session.folderCompare},
                                               {QStringLiteral("compareLeft"), session.compareLeft},
                                               {QStringLiteral("compareRight"), session.compareRight}}},
        {QStringLiteral("jumps"), QJsonObject{{QStringLiteral("back"), jumps(session.jumpsBack)},
                                              {QStringLiteral("forward"), jumps(session.jumpsForward)}}}};
    QDir().mkpath(m_directory);
    QSaveFile file(sessionFile(m_directory));
    if (!file.open(QIODevice::WriteOnly))
        return false;
    file.write(QJsonDocument(root).toJson());
    return file.commit();
}

void SessionStore::clear() const
{
    QFile::remove(sessionFile(m_directory));
    QDir(m_directory + QStringLiteral("/backup")).removeRecursively();
}

bool SessionStore::writeBackup(const QString &id, const PieceTable &text) const
{
    QDir().mkpath(m_directory + QStringLiteral("/backup"));
    QSaveFile file(backupPath(id));
    if (!file.open(QIODevice::WriteOnly))
        return false;
    for (qint64 position = 0; position < text.size(); position += kChunk) {
        const QByteArray chunk = text.read(position, kChunk);
        if (file.write(chunk) != chunk.size()) {
            file.cancelWriting();
            return false;
        }
    }
    return file.commit();
}

QByteArray SessionStore::readBackup(const QString &id) const
{
    QFile file(backupPath(id));
    if (!file.open(QIODevice::ReadOnly) || file.size() > kMaxBackupSize)
        return {};
    return file.readAll();
}

void SessionStore::removeBackup(const QString &id) const
{
    QFile::remove(backupPath(id));
}

void SessionStore::removeBackupsExcept(const QStringList &ids) const
{
    const QDir dir(m_directory + QStringLiteral("/backup"));
    for (const QString &name : dir.entryList({QStringLiteral("*.bak")}, QDir::Files)) {
        if (!ids.contains(QFileInfo(name).completeBaseName()))
            QFile::remove(dir.filePath(name));
    }
}

} // namespace wplus
