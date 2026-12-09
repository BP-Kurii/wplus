#pragma once

#include <wplus/PluginApi.h>

#include <QObject>
#include <QStringView>

#include <atomic>
#include <memory>

namespace wplus {

// Grey inline suggestions from the document itself: a small statistical model of its
// words, local and without any network. Inside a word it completes the word with the most
// frequent one the document has with that start (preferring words that followed the previous
// word before); after a word and a space it offers the words that most often followed it, as
// long as that is clear. For plain text and Markdown, optionally for other formats where the
// format has no suggestion of its own. An example of a plugin that supplies ghost text.
class TextPredictionPlugin : public QObject, public Plugin, public InlineSuggestionProvider
{
    Q_OBJECT
    Q_INTERFACES(wplus::Plugin)

public:
    struct Options
    {
        bool markdown = true;      // also in Markdown (plain text always)
        bool otherFormats = false; // in other formats when they have no suggestion
        int minCount = 2;          // how often a word or a pair must occur in the document
        bool operator==(const Options &) const = default;
    };

    QString id() const override { return QStringLiteral("org.wplus.textprediction"); }
    QString name() const override;
    QString description() const override;
    void initialize(PluginHost &host) override;
    void shutdown() override;
    PluginSettingsPage *createSettingsPage(QWidget *parent) override;

    void suggest(const InlineRequest &request, std::function<void(const QString &)> respond) override;

    Options options() const { return m_options; }
    void setOptions(const Options &options);
    // The prediction itself (any thread): `text` is the document up to the caret, `after` what
    // follows it on the line. Empty: nothing clear enough.
    static QString predict(QStringView text, QStringView after, int minCount);
    static constexpr qsizetype kMaxText = 256 * 1024; // characters before the caret that are read (typing stays fluent)

private:
    PluginHost *m_host = nullptr;
    Options m_options;
};

} // namespace wplus
