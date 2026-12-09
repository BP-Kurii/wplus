#pragma once

#include <wplus/PluginApi.h>

#include <QObject>

namespace wplus {

// The "HTTP headers" language: a status line (HTTP/1.1 200 OK) or a
// request line (GET https://... HTTP/1.1) followed by "Name: value" lines. Each message is
// a section of the structure tree (folding, path "HTTP/1.1 200 OK › Content-Type");
// display formatting breaks long values (cookies, Content-Security-Policy) at ";" or ",".
// The header parts of API call documents and HEAD answers use it.
class HttpHeadersFormat : public FormatPlugin
{
public:
    QString formatId() const override { return QStringLiteral("http-headers"); }
    QString formatName() const override { return QStringLiteral("HTTP Headers"); }
    int detect(const QString &fileName, QByteArrayView head) const override;
    SyntaxHighlighter *createHighlighter() const override;
    StructureTree analyze(QByteArrayView text, const std::atomic_bool &cancelled) const override;
    void formatLine(QByteArrayView line, const std::vector<Token> &tokens, std::vector<LineBreak> &breaks) const override;
    QString path(const StructureTree &tree, int node,
                 const std::function<QByteArray(qint64, qint64)> &read) const override;

    // Header lines up to this length stay on one row.
    static constexpr qsizetype kBreakLongerThan = 100;
    // Whether a line is a status line ("HTTP/1.1 200 OK") or a request line ("GET / HTTP/1.1").
    static bool isStartLine(QByteArrayView line);
};

class HttpHeadersPlugin : public QObject, public Plugin
{
    Q_OBJECT
    Q_INTERFACES(wplus::Plugin)

public:
    QString id() const override { return QStringLiteral("org.wplus.http-headers"); }
    QString name() const override;
    QString description() const override;
    void initialize(PluginHost &host) override;
    void shutdown() override;

private:
    PluginHost *m_host = nullptr;
    HttpHeadersFormat m_format;
};

} // namespace wplus
