#pragma once

#include "XmlData.h"

#include <wplus/PluginApi.h>

#include <QObject>

#include <atomic>

namespace wplus {

// The XML and HTML formats, one class with an HTML flag. Elements are the nodes
// of the structure tree (attributes their children), the status bar shows an XPath such
// as /catalog/book[2]/@id. HTML is lenient: void elements (<br>), optional end tags (</li>),
// unquoted and boolean attributes, names in any case, <script>/<style> contents as text.
// HTML embeds JavaScript (and JSON, TypeScript) in <script> and CSS in <style>.
class HtmlEmbedding : public EmbeddedLanguages
{
public:
    QStringList embeddedLanguages() const override;
    std::vector<EmbeddedRange> embeddedRanges(QByteArrayView text, const std::atomic_bool &cancelled) const override;
};

class XmlFormat : public FormatPlugin
{
public:
    explicit XmlFormat(bool html)
        : m_html(html)
    {
    }

    bool isHtml() const { return m_html; }
    QString formatId() const override { return m_html ? QStringLiteral("html") : QStringLiteral("xml"); }

    // Comment markers for Edit > Comment (1.22); reading and writing data, XML only
    // (1.28): HTML is a page, not data.
    void *extension(QByteArrayView name) override
    {
        if (name == QByteArrayView(kDataConverterExtension))
            return m_html ? nullptr : static_cast<DataConverter *>(&m_data);
        if (name == QByteArrayView(kHintedCompletionExtension)) // an XML Schema's hints (1.29)
            return m_html ? nullptr : static_cast<HintedCompletion *>(&m_hinted);
        if (name == QByteArrayView(kHintedInlineSuggestionExtension)) // and its grey suggestions (1.35)
            return m_html ? nullptr : static_cast<HintedInlineSuggestion *>(&m_hinted);
        if (name == QByteArrayView(kEmbeddedLanguagesExtension)) // scripts and styles (1.38)
            return m_html ? static_cast<EmbeddedLanguages *>(&m_embedding) : nullptr;
        return name == QByteArrayView(kCommentSyntaxExtension) ? &m_commentSyntax : nullptr;
    }
    QString formatName() const override { return m_html ? QStringLiteral("HTML") : QStringLiteral("XML"); }
    int detect(const QString &fileName, QByteArrayView head) const override;
    SyntaxHighlighter *createHighlighter() const override;
    StructureTree analyze(QByteArrayView text, const std::atomic_bool &cancelled) const override;
    // Display formatting of XML on one line (minified): each element on its own row.
    void formatLine(QByteArrayView line, const std::vector<Token> &tokens, std::vector<LineBreak> &breaks) const override;
    // ">" adds the end tag, "=" adds quotes, Enter between <a> and </a> indents.
    std::optional<TypingAction> typed(char32_t character, const TypingContext &context) const override;
    std::optional<TypingAction> newline(const TypingContext &context) const override;
    std::optional<TypingAction> backspace(const TypingContext &context) const override;
    // Element names after "<", the end tag after "</", attribute names inside a start tag.
    CompletionResult complete(const CompletionRequest &request) const override { return completeWith(request, nullptr); }
    // HTML: the values of href and src (<a>, <link>, <script>, <img> ...) are links, relative ones
    // to files beside the document (or, for a page from the web, beside its address).
    std::optional<LinkSpan> linkAt(QByteArrayView line, qsizetype offset) const override;
    // The same with an XML Schema's hints: its elements and attributes first, required
    // ones at the top, and the values of an attribute in its quotes.
    CompletionResult completeWith(const CompletionRequest &request, const CompletionHints *hints) const;
    // The grey suggestion from an XML Schema: a partly typed element or attribute name
    // completed, the next missing required attribute (name=""), the only allowed value, and on an
    // empty line in an element the next missing required child (<name></name>).
    std::optional<InlineSuggestion> suggestWithHints(const CompletionRequest &request, const CompletionHints &hints) const;
    // The next attribute of a start tag with its likely value, like the elements before.
    std::optional<InlineSuggestion> suggestInline(const CompletionRequest &request) const override;
    QString path(const StructureTree &tree, int node,
                 const std::function<QByteArray(qint64, qint64)> &read) const override;

    static constexpr size_t kMaxErrors = 1000;
    static constexpr int kMaxScannedNodes = 200000;

    // What the checks report (Preferences > Plugins > XML and HTML); read by analyze()
    // on worker threads.
    struct Options
    {
        bool strictHtml = false;       // HTML: every element needs its end tag (as in XHTML)
        bool warnDuplicateIds = true;  // an id="..." value twice in the document
        bool operator==(const Options &) const = default;
    };
    Options options() const { return {m_strictHtml, m_warnDuplicateIds}; }
    void setOptions(const Options &options)
    {
        m_strictHtml = options.strictHtml;
        m_warnDuplicateIds = options.warnDuplicateIds;
    }

private:
    bool m_html;
    std::atomic_bool m_strictHtml = false;
    std::atomic_bool m_warnDuplicateIds = true;

private:
    struct Hinted : HintedCompletion, HintedInlineSuggestion
    {
        const XmlFormat *format;
        explicit Hinted(const XmlFormat *f) : format(f) {}
        CompletionResult complete(const CompletionRequest &request, const CompletionHints &hints) const override
        {
            return format->completeWith(request, &hints);
        }
        std::optional<InlineSuggestion> suggestInline(const CompletionRequest &request, const CompletionHints &hints) const override
        {
            return format->suggestWithHints(request, hints);
        }
    };
    XmlDataConverter m_data;
    Hinted m_hinted{this};
    CommentSyntax m_commentSyntax{{}, QStringLiteral("<!--"), QStringLiteral("-->")};
    HtmlEmbedding m_embedding;
};

// Registers the XML and HTML formats.
class XmlPlugin : public QObject, public Plugin
{
    Q_OBJECT
    Q_INTERFACES(wplus::Plugin)

public:
    XmlPlugin();
    QString id() const override { return QStringLiteral("org.wplus.xml"); }
    QString name() const override;
    QString description() const override;
    void initialize(PluginHost &host) override;
    void shutdown() override;
    PluginSettingsPage *createSettingsPage(QWidget *parent) override;

    XmlFormat &xml() { return m_xml; }
    XmlFormat &html() { return m_html; }
    // Keeps the options (both formats) and analyzes open documents again.
    void setOptions(const XmlFormat::Options &options);

private:
    PluginHost *m_host = nullptr;
    XmlFormat m_xml;
    XmlFormat m_html;
};

} // namespace wplus
