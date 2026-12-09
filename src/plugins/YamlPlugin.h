#pragma once

#include "YamlData.h"

#include <wplus/PluginApi.h>

#include <QObject>

#include <algorithm>
#include <atomic>

namespace wplus {

// The YAML format: handled like JSON, but the structure comes from the
// indentation. Mappings are objects, sequences ("- ") arrays; flow collections
// ({a: 1}, [1, 2]) and block scalars (| and >) are understood. Errors: tabs in the
// indentation, lines indented to no level above, duplicate keys, unclosed strings
// and brackets. Several documents (---) are several roots of the tree.
class YamlFormat : public FormatPlugin
{
public:
    QString formatId() const override { return QStringLiteral("yaml"); }

    // Comment markers for Edit > Comment (1.22); reading and writing data (1.28);
    // completion with a schema's hints (1.29).
    void *extension(QByteArrayView name) override
    {
        if (name == QByteArrayView(kDataConverterExtension))
            return static_cast<DataConverter *>(&m_data);
        if (name == QByteArrayView(kHintedCompletionExtension))
            return static_cast<HintedCompletion *>(&m_hinted);
        if (name == QByteArrayView(kHintedInlineSuggestionExtension)) // a schema's grey suggestions (1.35)
            return static_cast<HintedInlineSuggestion *>(&m_hinted);
        return name == QByteArrayView(kCommentSyntaxExtension) ? &m_commentSyntax : nullptr;
    }
    QString formatName() const override { return QStringLiteral("YAML"); }
    int detect(const QString &fileName, QByteArrayView head) const override;
    SyntaxHighlighter *createHighlighter() const override;
    // Spaces of the indentation width (YAML never indents with tabs).
    QByteArray defaultIndentUnit() const override { return QByteArray(m_indentWidth, ' '); }
    StructureTree analyze(QByteArrayView text, const std::atomic_bool &cancelled) const override;
    // Enter: deeper after "key:" and "|", a new "- " item in a list of values, the next key of
    // an entry; an empty "- " ends the list. Quotes and brackets close themselves.
    std::optional<TypingAction> newline(const TypingContext &context) const override;
    std::optional<TypingAction> typed(char32_t character, const TypingContext &context) const override;
    std::optional<TypingAction> backspace(const TypingContext &context) const override;
    // Keys of the other entries of a list (the more have one, the higher) and of the file.
    CompletionResult complete(const CompletionRequest &request) const override { return completeWith(request, nullptr); }
    // The same with a schema's hints: its keys first, and after "key: " the values it allows.
    CompletionResult completeWith(const CompletionRequest &request, const CompletionHints *hints) const;
    // The grey suggestion from a JSON Schema: in an object, the next missing required
    // key, or a partly typed key completed from the schema.
    std::optional<InlineSuggestion> suggestWithHints(const CompletionRequest &request, const CompletionHints &hints) const;
    // In a list of entries: the next key with its likely value ("id: 4") as grey preview.
    std::optional<InlineSuggestion> suggestInline(const CompletionRequest &request) const override;
    // "$.users[1].name", like JSON.
    QString path(const StructureTree &tree, int node,
                 const std::function<QByteArray(qint64, qint64)> &read) const override;

    static constexpr size_t kMaxErrors = 1000;
    static constexpr int kMaxScannedNodes = 200000;

    // Preferences > Plugins > YAML; read on worker threads too.
    struct Options
    {
        int indentWidth = 2;           // spaces per level where the document shows none yet
        bool warnDuplicateKeys = true; // report a key twice in one mapping
        bool operator==(const Options &) const = default;
    };
    Options options() const { return {m_indentWidth, m_warnDuplicateKeys}; }
    void setOptions(const Options &options)
    {
        m_indentWidth = std::clamp(options.indentWidth, 1, 8);
        m_warnDuplicateKeys = options.warnDuplicateKeys;
    }

private:
    std::atomic_int m_indentWidth = 2;
    std::atomic_bool m_warnDuplicateKeys = true;

    struct Hinted : HintedCompletion, HintedInlineSuggestion
    {
        const YamlFormat *format;
        explicit Hinted(const YamlFormat *f) : format(f) {}
        CompletionResult complete(const CompletionRequest &request, const CompletionHints &hints) const override
        {
            return format->completeWith(request, &hints);
        }
        std::optional<InlineSuggestion> suggestInline(const CompletionRequest &request, const CompletionHints &hints) const override
        {
            return format->suggestWithHints(request, hints);
        }
    };
    YamlDataConverter m_data;
    Hinted m_hinted{this};
    CommentSyntax m_commentSyntax{QStringLiteral("#"), {}, {}};
};

// Registers the YAML format.
class YamlPlugin : public QObject, public Plugin
{
    Q_OBJECT
    Q_INTERFACES(wplus::Plugin)

public:
    QString id() const override { return QStringLiteral("org.wplus.yaml"); }
    QString name() const override;
    QString description() const override;
    void initialize(PluginHost &host) override;
    void shutdown() override;
    PluginSettingsPage *createSettingsPage(QWidget *parent) override;

    YamlFormat &format() { return m_format; }
    void setOptions(const YamlFormat::Options &options); // kept; open documents analyzed again

private:
    PluginHost *m_host = nullptr;
    YamlFormat m_format;
};

} // namespace wplus
