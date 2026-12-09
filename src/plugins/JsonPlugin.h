#pragma once

#include "JsonData.h"

#include <wplus/PluginApi.h>

#include <QObject>

#include <atomic>

namespace wplus {

// The JSON format: line-by-line highlighting, and a tolerant parser
// that builds the structure tree and reports syntax errors, including missing
// characters (comma, colon, quotes, brackets) at the position they belong.
class JsonFormat : public FormatPlugin
{
public:
    QString formatId() const override { return QStringLiteral("json"); }
    // Reading and writing data (1.28); completion with a schema's hints (1.29).
    void *extension(QByteArrayView name) override
    {
        if (name == QByteArrayView(kHintedCompletionExtension))
            return static_cast<HintedCompletion *>(&m_hinted);
        if (name == QByteArrayView(kHintedInlineSuggestionExtension)) // a schema's grey suggestions (1.35)
            return static_cast<HintedInlineSuggestion *>(&m_hinted);
        return name == QByteArrayView(kDataConverterExtension) ? static_cast<DataConverter *>(&m_data) : nullptr;
    }
    QString formatName() const override { return QStringLiteral("JSON"); }
    int detect(const QString &fileName, QByteArrayView head) const override;
    SyntaxHighlighter *createHighlighter() const override;
    StructureTree analyze(QByteArrayView text, const std::atomic_bool &cancelled) const override;
    // One value per row: breaks after "{", "[" and ",", and before "}" and "]".
    // Empty "{}" and "[]" stay together.
    void formatLine(QByteArrayView line, const std::vector<Token> &tokens, std::vector<LineBreak> &breaks) const override;
    std::optional<TypingAction> typed(char32_t character, const TypingContext &context) const override;
    std::optional<TypingAction> newline(const TypingContext &context) const override;
    std::optional<TypingAction> backspace(const TypingContext &context) const override;
    // Keys: those of sibling objects in the same array first (by how many have them),
    // then the other keys of the file. In an array of objects, after a comma: a new
    // entry with the keys of its siblings.
    CompletionResult complete(const CompletionRequest &request) const override { return completeWith(request, nullptr); }
    // The same with what w+ knows about the place (a JSON Schema): its keys first (required ones
    // at the top) with their descriptions, and after "key": the values it allows.
    CompletionResult completeWith(const CompletionRequest &request, const CompletionHints *hints) const;
    // The grey suggestion from a JSON Schema: in an object, the next missing required
    // key, or a partly typed key completed from the schema.
    std::optional<InlineSuggestion> suggestWithHints(const CompletionRequest &request, const CompletionHints &hints) const;
    // Grey previews: the next value of a key from its siblings (numbers and numbered or
    // ordinal texts continue, a value shared by most siblings repeats), and after a comma
    // in an array of objects a whole new entry with such values.
    std::optional<InlineSuggestion> suggestInline(const CompletionRequest &request) const override;
    // The value that likely follows `values` (raw JSON, in order), or empty.
    static QByteArray predictNext(const QList<QByteArray> &values);

    static constexpr int kMaxScannedNodes = 200000;
    QString path(const StructureTree &tree, int node,
                 const std::function<QByteArray(qint64, qint64)> &read) const override;

    static constexpr size_t kMaxErrors = 1000;

    // What the checks allow (Preferences > Plugins > JSON). Read by analyze() on worker
    // threads, set on the GUI thread.
    struct Options
    {
        bool allowComments = false;       // // and /* */ (JSONC)
        bool allowTrailingCommas = false; // [1, 2,]
        bool warnDuplicateKeys = true;    // a key twice in one object
        bool operator==(const Options &) const = default;
    };
    Options options() const;
    void setOptions(const Options &options);

private:
    std::atomic_bool m_allowComments = false;
    std::atomic_bool m_allowTrailingCommas = false;
    std::atomic_bool m_warnDuplicateKeys = true;

    struct Hinted : HintedCompletion, HintedInlineSuggestion
    {
        const JsonFormat *format;
        explicit Hinted(const JsonFormat *f) : format(f) {}
        CompletionResult complete(const CompletionRequest &request, const CompletionHints &hints) const override
        {
            return format->completeWith(request, &hints);
        }
        std::optional<InlineSuggestion> suggestInline(const CompletionRequest &request, const CompletionHints &hints) const override
        {
            return format->suggestWithHints(request, hints);
        }
    };
    JsonDataConverter m_data;
    Hinted m_hinted{this};
};

// Registers the JSON format.
class JsonPlugin : public QObject, public Plugin
{
    Q_OBJECT
    Q_INTERFACES(wplus::Plugin)

public:
    QString id() const override { return QStringLiteral("org.wplus.json"); }
    QString name() const override;
    QString description() const override;
    void initialize(PluginHost &host) override;
    void shutdown() override;
    PluginSettingsPage *createSettingsPage(QWidget *parent) override;

    JsonFormat &format() { return m_format; }
    // Keeps the options and analyzes open JSON documents again.
    void setOptions(const JsonFormat::Options &options);

private:
    PluginHost *m_host = nullptr;
    JsonFormat m_format;
};

} // namespace wplus
