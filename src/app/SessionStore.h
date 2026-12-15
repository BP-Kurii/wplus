#pragma once

#include "AppliedStructure.h"
#include "core/Document.h"
#include "core/TextMarks.h"
#include "JumpHistory.h"

#include <QDateTime>
#include <QString>
#include <QStringList>

#include <vector>

namespace wplus {

// One tab of a saved session.
struct SessionTab
{
    QString id;            // stable id; names the backup file
    QString path;          // empty for an untitled document
    QString untitledName;  // e.g. "new 1"
    bool modified = false; // has unsaved changes
    bool hasBackup = false; // the unsaved text is in the backup file
    QString encoding;      // key, see encodingKey()
    bool crlf = false;
    bool cr = false;       // classic Mac line endings
    bool readOnly = false; // write-protected (by the user, not by following)
    bool follow = false;   // follows the file like tail -f
    // The log filter below the editor: shown, its levels (bits of LogLevel), its text.
    bool logFilter = false;
    int logLevels = 0;
    QString logText;
    bool logStatistics = false; // the log statistics tab
    bool logSevereOnly = true;
    qint64 caret = 0;
    qint64 anchor = 0;
    qint64 firstLine = 0;
    QString view;          // "text", "hex" or "split" (empty: text)
    QString graphic;       // the graphic view: "only", "beside" (empty: off)
    bool pinned = false;   // pinned tab
    QString format;        // chosen in the Language menu: a format id, "text", or empty (detected)
    QString remote;        // a copy of a file on a server: its address (ftp, ftps, sftp), saving uploads it
    std::vector<qint64> bookmarks;        // line start offsets
    std::vector<TextHighlight> highlights; // highlighted ranges
    // the split editor's second half, and an indentation the user chose in the status
    // bar ("tabs:4", "spaces:2"; empty: detected or from .editorconfig).
    bool split = false;
    qint64 secondCaret = 0;
    qint64 secondAnchor = 0;
    qint64 secondFirstLine = 0;
    QString indentation;
    int csvHeader = -1; // CSV: -1 as detected, 0 no header row, 1 the first row is the header
    bool csvTable = false; // CSV: the table view instead of the text
    std::vector<AppliedStructure> structures; // applied over the file in the hex view
    bool structuresDecided = false;            // applied or removed once: no automatic template
    // The file as it was when the session was saved, to notice changes made since.
    qint64 fileSize = -1;
    QDateTime fileModified;

    bool operator==(const SessionTab &) const = default;
};

struct Session
{
    std::vector<SessionTab> tabs;
    int active = -1;
    // side panels and the jump history.
    bool outline = false;
    bool folderTree = false;
    QString folderRoot;
    // The folder comparison: its folders, and whether the dock was open.
    bool folderCompare = false;
    QString compareLeft;
    QString compareRight;
    std::vector<JumpPosition> jumpsBack;
    std::vector<JumpPosition> jumpsForward;

    bool operator==(const Session &) const = default;
};

// Reads and writes the session (session.json) and the backups of unsaved
// documents in one directory. Used for "hot exit" and crash recovery.
class SessionStore
{
public:
    // Upper bound for reading a backup back (the setting is much lower by default).
    static constexpr qint64 kMaxBackupSize = qint64(1024) * 1024 * 1024;

    explicit SessionStore(const QString &directory);

    QString directory() const { return m_directory; }
    Session load() const;
    bool save(const Session &session) const;
    void clear() const; // removes the session and all backups

    QString backupPath(const QString &id) const;
    // Writes the document's bytes as the backup of tab `id` (safe to call on a worker thread).
    bool writeBackup(const QString &id, const PieceTable &text) const;
    QByteArray readBackup(const QString &id) const;
    void removeBackup(const QString &id) const;
    // Deletes backups of tabs that are no longer in the session.
    void removeBackupsExcept(const QStringList &ids) const;

private:
    QString m_directory;
};

} // namespace wplus
