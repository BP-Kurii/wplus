#include "LogPlugin.h"

#include <wplus/LogLevel.h>

#include <QCoreApplication>
#include <QFileInfo>

#include <algorithm>

namespace wplus {

namespace {

TokenKind kindOf(LogLevel level)
{
    switch (level) {
    case LogLevel::Error: return TokenKind::LogError;
    case LogLevel::Warning: return TokenKind::LogWarning;
    case LogLevel::Info: return TokenKind::LogInfo;
    case LogLevel::Debug: return TokenKind::LogDebug;
    case LogLevel::Trace: return TokenKind::LogTrace;
    case LogLevel::None: break;
    }
    return TokenKind::Plain;
}

class LogHighlighter : public SyntaxHighlighter
{
public:
    void highlightLine(QByteArrayView line, std::vector<Token> &tokens) const override
    {
        const LogLevelMatch time = detectLogTimestamp(line);
        const LogLevelMatch level = detectLogLevel(line);
        Token levelToken;
        if (level.level != LogLevel::None) {
            levelToken = {level.start, level.length, kindOf(level.level), quint8(StyleBold)};
            if (level.level == LogLevel::Error || level.level == LogLevel::Warning)
                levelToken.style |= StyleLineTint;
        }
        const bool timeFirst = time.length > 0 && (levelToken.length == 0 || time.start + time.length <= levelToken.start);
        if (timeFirst)
            tokens.push_back({time.start, time.length, TokenKind::Timestamp});
        if (levelToken.length > 0)
            tokens.push_back(levelToken);
    }
};

// Most of the first lines have a level or start with a time stamp.
bool looksLikeLog(QByteArrayView head)
{
    int lines = 0;
    int logLines = 0;
    for (qsizetype start = 0; start < head.size() && lines < 20;) {
        qsizetype end = head.indexOf('\n', start);
        if (end < 0)
            end = head.size();
        QByteArrayView line = head.sliced(start, end - start);
        if (line.endsWith('\r'))
            line.chop(1);
        start = end + 1;
        if (line.trimmed().isEmpty() || line.front() == ' ' || line.front() == '\t')
            continue; // continuation lines (stack traces) say nothing
        ++lines;
        if (detectLogLevel(line).level != LogLevel::None || detectLogTimestamp(line).length > 0)
            ++logLines;
    }
    return lines >= 3 && logLines * 10 >= lines * 7;
}

} // namespace

QString LogFormat::formatName() const
{
    return QCoreApplication::translate("wplus::LogPlugin", "Log");
}

int LogFormat::detect(const QString &fileName, QByteArrayView head) const
{
    const QString name = QFileInfo(fileName).fileName().toLower();
    const QString suffix = QFileInfo(fileName).suffix().toLower();
    if (suffix == QLatin1String("log") || name.contains(QLatin1String(".log.")) || name == QLatin1String("error_log")
        || name == QLatin1String("access_log") || name.endsWith(QLatin1String("_log")))
        return 90;
    if ((suffix.isEmpty() || suffix == QLatin1String("txt") || suffix == QLatin1String("out")) && looksLikeLog(head))
        return 40;
    return 0;
}

SyntaxHighlighter *LogFormat::createHighlighter() const
{
    return new LogHighlighter;
}

StructureTree LogFormat::analyze(QByteArrayView, const std::atomic_bool &) const
{
    return {}; // no structure: the log filter and statistics read the lines themselves
}

QString LogPlugin::name() const
{
    return tr("Log files");
}

QString LogPlugin::description() const
{
    return tr("Colored log levels and time stamps for log files (PHP, Apache, nginx, Python and more).");
}

void LogPlugin::initialize(PluginHost &host)
{
    m_host = &host;
    host.addFormat(&m_format);
}

void LogPlugin::shutdown()
{
    if (m_host)
        m_host->removeFormat(&m_format);
}

} // namespace wplus
