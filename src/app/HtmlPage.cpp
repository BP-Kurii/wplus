#include "HtmlPage.h"

#include "core/NetworkPath.h"
#include "editor/EditorTheme.h"
#include "editor/FormatRegistry.h"

#include <wplus/PluginApi.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QUrl>

#include <memory>

namespace wplus::HtmlPage {

namespace {

constexpr int kKinds = int(TokenKind::Program) + 1;
constexpr qint64 kMaxImage = 20 * 1024 * 1024;

QString escape(QStringView text)
{
    QString out;
    out.reserve(text.size() + 16);
    for (const QChar c : text) {
        switch (c.unicode()) {
        case '&': out += QLatin1String("&amp;"); break;
        case '<': out += QLatin1String("&lt;"); break;
        case '>': out += QLatin1String("&gt;"); break;
        case '"': out += QLatin1String("&quot;"); break;
        default: out += c;
        }
    }
    return out;
}

// The token colors of a theme as CSS rules (.t<kind>).
QString tokenRules(const EditorTheme &theme)
{
    QString css;
    for (int k = 1; k < kKinds; ++k)
        css += QStringLiteral(".t%1{color:%2}").arg(k).arg(theme.tokenColor(TokenKind(k)).name());
    css += QStringLiteral(".source{background:%1;color:%2}.ln{color:%3}")
               .arg(theme.background.name(), theme.text.name(), theme.lineNumber.name());
    return css;
}

QString styleSheet()
{
    const EditorTheme light = EditorTheme::light();
    const EditorTheme dark = EditorTheme::dark();
    QString css = QStringLiteral(
        ":root{color-scheme:light dark}"
        "body{margin:0;background:#ffffff;color:#1f2328;font:16px/1.6 -apple-system,'Segoe UI',Ubuntu,'Noto Sans',Helvetica,Arial,sans-serif}"
        "main{max-width:980px;margin:0 auto;padding:32px 24px}"
        "h1,h2{border-bottom:1px solid #d1d9e0;padding-bottom:.3em}"
        "h1,h2,h3,h4,h5,h6{margin:24px 0 16px;font-weight:600;line-height:1.25}"
        "a{color:#0969da;text-decoration:none}a:hover{text-decoration:underline}"
        "code,pre{font-family:ui-monospace,'Cascadia Mono','DejaVu Sans Mono',Consolas,monospace;font-size:85%}"
        "code{background:#eff1f3;border-radius:6px;padding:.2em .4em}"
        "pre{background:#f6f8fa;border-radius:6px;padding:16px;overflow:auto;line-height:1.45}"
        "pre code{background:none;padding:0;font-size:100%}"
        "blockquote{margin:0 0 16px;padding:0 1em;color:#59636e;border-left:.25em solid #d1d9e0}"
        "table{border-collapse:collapse;margin:0 0 16px;display:block;overflow:auto}"
        "th,td{border:1px solid #d1d9e0;padding:6px 13px}th{font-weight:600;background:#f6f8fa}"
        "tr:nth-child(2n) td{background:#f6f8fa}"
        "img{max-width:100%}hr{border:0;border-top:4px solid #d1d9e0;margin:24px 0}"
        ".task-list-item{list-style:none}.task-list-item input{margin:0 .3em .25em -1.4em;vertical-align:middle}"
        ".toc{background:#f6f8fa;border-radius:6px;padding:8px 16px;margin-bottom:24px}.toc ul{padding-left:1.2em;margin:4px 0}"
        ".alert{border-left:.25em solid #0969da;padding:8px 16px;margin-bottom:16px}.alert-title{font-weight:600;margin:0}"
        ".alert-tip{border-color:#1a7f37}.alert-important{border-color:#8250df}.alert-warning{border-color:#9a6700}.alert-caution{border-color:#d1242f}"
        ".footnotes{font-size:85%;color:#59636e}"
        ".source{margin:0;padding:16px;border-radius:0;font-size:14px;white-space:pre}"
        ".ln{display:inline-block;min-width:3em;padding-right:1em;text-align:right;user-select:none}"
        ".b{font-weight:bold}.i{font-style:italic}.s{text-decoration:line-through}.u{text-decoration:underline}");
    css += tokenRules(light);
    css += QStringLiteral(
               "@media (prefers-color-scheme:dark){"
               "body{background:#0d1117;color:#e6edf3}h1,h2{border-color:#3d444d}a{color:#4493f8}"
               "code{background:#2a313c}pre,th,tr:nth-child(2n) td,.toc{background:#151b23}"
               "blockquote,.footnotes{color:#9198a1;border-color:#3d444d}th,td{border-color:#3d444d}hr{border-color:#3d444d}%1}")
               .arg(tokenRules(dark));
    return css;
}

QString page(const QString &title, const QString &body, bool source)
{
    return QStringLiteral("<!DOCTYPE html>\n<html>\n<head>\n<meta charset=\"utf-8\">\n"
                          "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
                          "<meta name=\"generator\" content=\"w+\">\n<title>%1</title>\n<style>%2</style>\n</head>\n"
                          "<body%3>\n%4</body>\n</html>\n")
        .arg(escape(title), styleSheet(), source ? QStringLiteral(" class=\"source\"") : QString(),
             source ? body : QStringLiteral("<main>\n%1</main>\n").arg(body));
}

} // namespace

QString highlight(const QString &text, FormatPlugin *format)
{
    if (!format)
        return escape(text);
    std::unique_ptr<SyntaxHighlighter> highlighter(format->createHighlighter());
    QString out;
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (qsizetype n = 0; n < lines.size(); ++n) {
        if (n)
            out += QLatin1Char('\n');
        const QByteArray line = lines[n].toUtf8();
        std::vector<Token> tokens;
        if (highlighter)
            highlighter->highlightLine(line, tokens);
        qsizetype at = 0;
        for (const Token &token : tokens) {
            if (token.start < at || token.start >= line.size())
                continue;
            out += escape(QString::fromUtf8(line.mid(at, token.start - at)));
            const QString content = escape(QString::fromUtf8(line.mid(token.start, token.length)));
            QString classes;
            if (token.kind != TokenKind::Plain)
                classes = QStringLiteral("t%1").arg(int(token.kind));
            if (token.style & StyleBold)
                classes += QLatin1String(" b");
            if (token.style & StyleItalic)
                classes += QLatin1String(" i");
            if (token.style & StyleStrikethrough)
                classes += QLatin1String(" s");
            if (token.style & StyleUnderline)
                classes += QLatin1String(" u");
            classes = classes.trimmed();
            out += classes.isEmpty() ? content : QStringLiteral("<span class=\"%1\">%2</span>").arg(classes, content);
            at = token.start + token.length;
        }
        out += escape(QString::fromUtf8(line.mid(at)));
    }
    return out;
}

FormatPlugin *formatForLanguage(const FormatRegistry *formats, const QString &language)
{
    if (!formats || language.isEmpty())
        return nullptr;
    static const QHash<QString, QString> aliases{
        {QStringLiteral("js"), QStringLiteral("javascript")}, {QStringLiteral("ts"), QStringLiteral("typescript")},
        {QStringLiteral("sh"), QStringLiteral("sh")},         {QStringLiteral("bash"), QStringLiteral("sh")},
        {QStringLiteral("shell"), QStringLiteral("sh")},      {QStringLiteral("zsh"), QStringLiteral("sh")},
        {QStringLiteral("py"), QStringLiteral("py")},         {QStringLiteral("python"), QStringLiteral("py")},
        {QStringLiteral("yml"), QStringLiteral("yaml")},      {QStringLiteral("md"), QStringLiteral("markdown")},
        {QStringLiteral("ps1"), QStringLiteral("ps1")},       {QStringLiteral("powershell"), QStringLiteral("ps1")},
        {QStringLiteral("c++"), QStringLiteral("cpp")},       {QStringLiteral("cs"), QStringLiteral("cs")},
        {QStringLiteral("csharp"), QStringLiteral("cs")},     {QStringLiteral("rb"), QStringLiteral("rb")},
        {QStringLiteral("ruby"), QStringLiteral("rb")},       {QStringLiteral("rust"), QStringLiteral("rs")},
        {QStringLiteral("golang"), QStringLiteral("go")},     {QStringLiteral("bat"), QStringLiteral("bat")},
        {QStringLiteral("batch"), QStringLiteral("bat")},     {QStringLiteral("cmd"), QStringLiteral("bat")},
    };
    const QString key = language.toLower();
    if (FormatPlugin *format = formats->format(key))
        return format;
    // By the language's file extension (also the aliases above).
    const QString extension = aliases.value(key, key);
    if (FormatPlugin *format = formats->format(extension))
        return format;
    FormatPlugin *byName = formats->formatFor(QStringLiteral("code.") + extension, {});
    return byName;
}

QString dataUri(const QString &source, const QString &directory)
{
    const QUrl url(source);
    if (!url.isRelative() && url.scheme() != QLatin1String("file"))
        return {}; // http(s), data: ... stay
    const QString path = url.isLocalFile() ? url.toLocalFile() : QDir(directory).absoluteFilePath(QUrl::fromPercentEncoding(source.toUtf8()));
    // Only pictures, and none from another computer: the page is passed on, and a file from
    // elsewhere must not put ~/.ssh/id_rsa or the user's Windows sign-in into it.
    if (!mayReadBySelf(path, directory))
        return {};
    QFile file(path);
    if (file.size() > kMaxImage || !file.open(QIODevice::ReadOnly))
        return {};
    const QString mime = QMimeDatabase().mimeTypeForFile(path, QMimeDatabase::MatchContent).name();
    if (!mime.startsWith(QLatin1String("image/")))
        return {};
    return QStringLiteral("data:%1;base64,%2").arg(mime, QString::fromLatin1(file.readAll().toBase64()));
}

QString build(const QByteArray &text, FormatPlugin *format, const FormatRegistry *formats, const Options &options,
              const QString &fileName, const QString &directory)
{
    const auto *exporter = format ? static_cast<const HtmlExporter *>(format->extension(kHtmlExporterExtension)) : nullptr;
    if (options.rendered && exporter) {
        HtmlExportRequest request;
        request.tableOfContents = options.tableOfContents;
        request.highlightCode = [formats](const QString &language, const QString &code) -> QString {
            FormatPlugin *codeFormat = formatForLanguage(formats, language);
            return codeFormat ? highlight(code, codeFormat) : QString();
        };
        if (options.embedImages)
            request.imageSource = [directory](const QString &source) { return dataUri(source, directory); };
        const HtmlExport result = exporter->toHtml(text, request);
        return page(result.title.isEmpty() ? fileName : result.title, result.body, false);
    }
    // The source with the editor's colors.
    QString body = QLatin1String("<pre class=\"source\"><code>");
    QString content = QString::fromUtf8(text);
    content.remove(QLatin1Char('\r'));
    if (content.endsWith(QLatin1Char('\n')))
        content.chop(1);
    const QString colored = highlight(content, format);
    if (options.lineNumbers) {
        const QStringList lines = colored.split(QLatin1Char('\n'));
        for (qsizetype n = 0; n < lines.size(); ++n)
            body += QStringLiteral("%1<span class=\"ln\">%2</span>%3").arg(n ? QStringLiteral("\n") : QString()).arg(n + 1).arg(lines[n]);
    } else {
        body += colored;
    }
    body += QLatin1String("</code></pre>\n");
    return page(fileName, body, true);
}

} // namespace wplus::HtmlPage
