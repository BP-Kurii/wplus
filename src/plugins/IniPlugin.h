#pragma once

#include "IniData.h"

#include <wplus/PluginApi.h>

#include <QObject>

namespace wplus {

// The INI format: [sections], key = value (or key: value), comments with ; and #.
// Sections are the blocks of the structure tree (folding, block highlighting,
// "[section] › key" in the status bar). Values are colored by kind.
class IniFormat : public FormatPlugin
{
public:
    QString formatId() const override { return QStringLiteral("ini"); }

    // Comment markers for Edit > Comment (1.22); reading and writing data (1.28).
    void *extension(QByteArrayView name) override
    {
        if (name == QByteArrayView(kDataConverterExtension))
            return static_cast<DataConverter *>(&m_data);
        return name == QByteArrayView(kCommentSyntaxExtension) ? &m_commentSyntax : nullptr;
    }
    QString formatName() const override { return QStringLiteral("INI"); }
    int detect(const QString &fileName, QByteArrayView head) const override;
    SyntaxHighlighter *createHighlighter() const override;
    StructureTree analyze(QByteArrayView text, const std::atomic_bool &cancelled) const override;
    std::optional<TypingAction> typed(char32_t character, const TypingContext &context) const override;
    std::optional<TypingAction> backspace(const TypingContext &context) const override;
    // Keys used in other sections (the more sections have one, the higher).
    CompletionResult complete(const CompletionRequest &request) const override;
    // The value of a key, continued from the same key in the sections before.
    std::optional<InlineSuggestion> suggestInline(const CompletionRequest &request) const override;
    QString path(const StructureTree &tree, int node,
                 const std::function<QByteArray(qint64, qint64)> &read) const override;

    static constexpr size_t kMaxErrors = 1000;

    // Preferences > Plugins > INI.
    enum class Comments : quint8 { Both, Semicolon, Hash }; // which characters start a comment
    struct Options
    {
        Comments comments = Comments::Both;
        bool reportDuplicates = true; // a key twice in one section, a section twice
        bool operator==(const Options &) const = default;
    };
    Options options() const;
    void setOptions(const Options &options); // GUI thread; highlighting and analysis follow

private:
    IniDataConverter m_data;
    CommentSyntax m_commentSyntax{QStringLiteral(";"), {}, {}};
};

// Registers the INI format.
class IniPlugin : public QObject, public Plugin
{
    Q_OBJECT
    Q_INTERFACES(wplus::Plugin)

public:
    QString id() const override { return QStringLiteral("org.wplus.ini"); }
    QString name() const override;
    QString description() const override;
    void initialize(PluginHost &host) override;
    void shutdown() override;
    PluginSettingsPage *createSettingsPage(QWidget *parent) override;

    IniFormat &format() { return m_format; }
    void setOptions(const IniFormat::Options &options); // kept; open documents analyzed again

private:
    PluginHost *m_host = nullptr;
    IniFormat m_format;
};

} // namespace wplus
