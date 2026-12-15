#pragma once

#include "core/wplus_core_export.h"

#include <QByteArray>
#include <QString>

#include <optional>

namespace wplus::Ftp {

// What an FTP server says, read safely: a server is a stranger (a link in a document can lead
// to any server), so lines and replies have limits and nothing it sends is trusted beyond them.
struct Reply
{
    int code = 0;
    QString text; // all lines of a multi-line reply, joined with '\n'
};

class WPLUS_CORE_EXPORT ReplyReader
{
public:
    static constexpr qsizetype kMaxLine = 8 * 1024;
    static constexpr int kMaxLines = 2000;

    void feed(const QByteArray &bytes);
    // The next complete reply, if one is there.
    std::optional<Reply> next();
    // The server broke the limits or the protocol: stop talking to it.
    bool failed() const { return m_failed; }

private:
    QByteArray m_buffer;
    QByteArray m_pending; // the lines of a multi-line reply so far
    int m_pendingLines = 0;
    bool m_failed = false;
};

// The data port of a "229 (|||port|)" or "227 (h1,h2,h3,h4,p1,p2)" reply (the address of the
// 227 reply is ignored: data always goes to the control connection's host).
WPLUS_CORE_EXPORT std::optional<quint16> passivePort(int code, const QString &text);
// "213 1234": the size; nullopt for anything else.
WPLUS_CORE_EXPORT std::optional<qint64> replySize(const QString &text);
// A MLST reply's "perm=" fact: whether the file may be written; nullopt when it is not there.
WPLUS_CORE_EXPORT std::optional<bool> mayWrite(const QString &text);
// Text that may go into a command line of the control connection or an sftp batch: no line
// breaks or other control characters (they would start a second command).
WPLUS_CORE_EXPORT bool safeArgument(const QString &text);

} // namespace wplus::Ftp
