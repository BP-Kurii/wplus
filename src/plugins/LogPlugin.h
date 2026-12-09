#pragma once

#include <wplus/PluginApi.h>

#include <QObject>

namespace wplus {

// Log files: the level of each line (wplus/LogLevel.h) in its color, error and
// warning lines with a faint background, time stamps dimmed. Line-local only; the log filter
// and the statistics of the window use the same level detection.
class LogFormat : public FormatPlugin
{
public:
    QString formatId() const override { return QStringLiteral("log"); }
    QString formatName() const override;
    // *.log, app.log.1, error_log, access_log; files without a suffix and .txt by content.
    int detect(const QString &fileName, QByteArrayView head) const override;
    SyntaxHighlighter *createHighlighter() const override;
    StructureTree analyze(QByteArrayView text, const std::atomic_bool &cancelled) const override;
    QString path(const StructureTree &, int, const std::function<QByteArray(qint64, qint64)> &) const override { return {}; }
};

class LogPlugin : public QObject, public Plugin
{
    Q_OBJECT
    Q_INTERFACES(wplus::Plugin)

public:
    QString id() const override { return QStringLiteral("org.wplus.log"); }
    QString name() const override;
    QString description() const override;
    void initialize(PluginHost &host) override;
    void shutdown() override;

private:
    PluginHost *m_host = nullptr;
    LogFormat m_format;
};

} // namespace wplus
