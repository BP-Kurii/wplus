#include "core/FtpReply.h"

#include <QRegularExpression>

namespace wplus::Ftp {

namespace {

bool isCode(const QByteArray &line)
{
    return line.size() >= 3 && line[0] >= '1' && line[0] <= '5' && line[1] >= '0' && line[1] <= '9' && line[2] >= '0'
           && line[2] <= '9' && (line.size() == 3 || line[3] == ' ' || line[3] == '-');
}

} // namespace

void ReplyReader::feed(const QByteArray &bytes)
{
    if (m_failed)
        return;
    m_buffer += bytes;
    // A line that never ends: the server is not speaking FTP.
    if (!m_buffer.contains('\n') && m_buffer.size() > kMaxLine)
        m_failed = true;
}

std::optional<Reply> ReplyReader::next()
{
    while (!m_failed) {
        const qsizetype end = m_buffer.indexOf('\n');
        if (end < 0)
            return std::nullopt;
        if (end > kMaxLine) {
            m_failed = true;
            return std::nullopt;
        }
        QByteArray line = m_buffer.left(end);
        m_buffer.remove(0, end + 1);
        if (line.endsWith('\r'))
            line.chop(1);
        if (m_pending.isEmpty()) {
            if (!isCode(line)) {
                m_failed = true;
                return std::nullopt;
            }
            if (line.size() > 3 && line[3] == '-') { // a multi-line reply: until "<code> "
                m_pending = line;
                m_pendingLines = 1;
                continue;
            }
            return Reply{line.left(3).toInt(), QString::fromUtf8(line)};
        }
        if (++m_pendingLines > kMaxLines) {
            m_failed = true;
            return std::nullopt;
        }
        m_pending += '\n' + line;
        if (line.startsWith(m_pending.left(3) + ' ') || line == m_pending.left(3)) {
            Reply reply{m_pending.left(3).toInt(), QString::fromUtf8(m_pending)};
            m_pending.clear();
            m_pendingLines = 0;
            return reply;
        }
    }
    return std::nullopt;
}

std::optional<quint16> passivePort(int code, const QString &text)
{
    if (code == 229) {
        static const QRegularExpression epsv(QStringLiteral("\\(([!-~])\\1\\1(\\d{1,5})\\1\\)"));
        if (const QRegularExpressionMatch m = epsv.match(text); m.hasMatch()) {
            const uint port = m.captured(2).toUInt();
            if (port > 0 && port <= 65535)
                return quint16(port);
        }
        return std::nullopt;
    }
    if (code == 227) {
        static const QRegularExpression pasv(QStringLiteral("(\\d{1,3}),(\\d{1,3}),(\\d{1,3}),(\\d{1,3}),(\\d{1,3}),(\\d{1,3})"));
        if (const QRegularExpressionMatch m = pasv.match(text); m.hasMatch()) {
            const uint high = m.captured(5).toUInt();
            const uint low = m.captured(6).toUInt();
            if (high <= 255 && low <= 255 && (high | low) != 0)
                return quint16(high * 256 + low);
        }
    }
    return std::nullopt;
}

std::optional<qint64> replySize(const QString &text)
{
    static const QRegularExpression size(QStringLiteral("^213 (\\d{1,18})\\s*$"));
    if (const QRegularExpressionMatch m = size.match(text); m.hasMatch())
        return m.captured(1).toLongLong();
    return std::nullopt;
}

std::optional<bool> mayWrite(const QString &text)
{
    static const QRegularExpression perm(QStringLiteral("(?:^|[ ;])perm=([a-z]*)(?:;|$)"), QRegularExpression::CaseInsensitiveOption);
    if (const QRegularExpressionMatch m = perm.match(text); m.hasMatch())
        return m.captured(1).contains(QLatin1Char('w'), Qt::CaseInsensitive);
    return std::nullopt;
}

bool safeArgument(const QString &text)
{
    for (const QChar c : text) {
        if (c.unicode() < 0x20 || c.unicode() == 0x7f || c == QChar::LineSeparator || c == QChar::ParagraphSeparator)
            return false;
    }
    return true;
}

} // namespace wplus::Ftp
