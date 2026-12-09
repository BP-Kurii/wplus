#pragma once

#include <wplus/PluginApi.h>

#include <QColor>
#include <QMutex>

#include <QObject>

namespace wplus {

// The Markdown format: inline formatting (bold, italic,
// strikethrough, code, links, images) with dimmed markup characters, headings
// as the sections of the structure tree (folding, "Chapter › Section" path),
// fenced code blocks, list continuation on Enter and links to open. Step 2
//: concealed markup, heading sizes, images, checkboxes, bullets, rules.
class MarkdownFormat : public FormatPlugin
{
public:
    // How the rendered view draws code blocks, quotes and tables (Preferences >
    // Plugins > Markdown). Read by analyze() on a worker thread, so it is guarded.
    struct BlockStyle
    {
        bool codeBoxes = true;
        bool quoteBoxes = true;
        bool tables = true;
        QColor codeBackground = QColor::fromRgb(0xF6F8FA);
        QColor codeBorder = QColor::fromRgb(0xD0D7DE);
        QColor quoteBackground = QColor::fromRgb(0xFFF8DC);
        QColor quoteBorder = QColor::fromRgb(0xE8D9A0);
        QColor tableBorder = QColor::fromRgb(0xD0D7DE);
        QColor tableHeader = QColor::fromRgb(0xF0F3F6);
        int padding = 6;
        bool operator==(const BlockStyle &) const = default;
    };
    void setBlockStyle(const BlockStyle &style);
    BlockStyle blockStyle() const;

    QString formatId() const override { return QStringLiteral("markdown"); }

    // Comment markers for Edit > Comment (1.22) and the toolbar's drop-downs (1.23).
    void *extension(QByteArrayView name) override;
    QString formatName() const override { return QStringLiteral("Markdown"); }
    int detect(const QString &fileName, QByteArrayView head) const override;
    SyntaxHighlighter *createHighlighter() const override;
    StructureTree analyze(QByteArrayView text, const std::atomic_bool &cancelled) const override;
    // Enter continues a list (or quote) with a new item, an empty item ends it;
    // Ctrl+Enter (soft break) continues the same item on a new line.
    std::optional<TypingAction> newline(const TypingContext &context) const override;
    std::optional<TypingAction> typed(char32_t character, const TypingContext &context) const override;
    // Backspace right after an empty item's marker removes the marker.
    std::optional<TypingAction> backspace(const TypingContext &context) const override;
    std::optional<LinkSpan> linkAt(QByteArrayView line, qsizetype offset) const override;
    // Images (![alt](a.png){width=300} and <img src=...>), task checkboxes, bullets and rules.
    void inlineObjects(QByteArrayView line, std::vector<InlineObject> &objects) const override;
    std::optional<QByteArray> resizedImage(QByteArrayView markup, int width) const override;
    // List items: wrapped rows align with the item's text, a little space between items,
    // the marker stays drawn while the item's text is edited.
    LineFormat lineFormat(QByteArrayView line) const override;
    // The Format toolbar: bold, italic, strikethrough, code, link, headings,
    // lists, task lists, quotes. Active ones are checked; applying an active one removes it.
    std::vector<FormatCommand> commands() const override;
    QStringList activeCommands(const FormatRequest &request) const override;
    std::optional<FormatEdit> applyCommand(const QString &id, const FormatRequest &request) const override;
    // Tables: "table", "table:new", "table:convert", "table:pattern" with form values.
    std::optional<FormatEdit> tableCommand(const QString &id, const FormatRequest &request) const;
    // The forms of the table commands (1.49), rebuilt on each call (GUI thread).
    const std::vector<FormatCommandForm> &forms();
    QString path(const StructureTree &tree, int node,
                 const std::function<QByteArray(qint64, qint64)> &read) const override;

private:
    mutable QMutex m_styleMutex;
    BlockStyle m_style;

private:
    CommentSyntax m_commentSyntax{{}, QStringLiteral("<!--"), QStringLiteral("-->")};
    std::vector<FormatCommandVariant> m_variants; // rebuilt by extension() (GUI thread)
    std::vector<FormatCommandForm> m_forms;       // the same (1.49: tables)
};

// Registers the Markdown format.
class MarkdownPlugin : public QObject, public Plugin
{
    Q_OBJECT
    Q_INTERFACES(wplus::Plugin)

public:
    QString id() const override { return QStringLiteral("org.wplus.markdown"); }
    QString name() const override;
    QString description() const override;
    void initialize(PluginHost &host) override;
    void shutdown() override;
    // Preferences > Plugins > Markdown: code boxes, quote boxes, tables.
    PluginSettingsPage *createSettingsPage(QWidget *parent) override;
    const MarkdownFormat &format() const { return m_format; }
    // Stores the style and lets open documents take it (their structure is analyzed again).
    void setBlockStyle(const MarkdownFormat::BlockStyle &style);

private:
    PluginHost *m_host = nullptr;

public:
    PluginHost *host() const { return m_host; }

private:
    MarkdownFormat m_format;
};

} // namespace wplus
