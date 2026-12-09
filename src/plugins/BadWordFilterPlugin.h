#pragma once

#include <wplus/PluginApi.h>

#include <QAction>
#include <QObject>
#include <QPointer>
#include <QRegularExpression>

namespace wplus {

// The filter itself: finds the configured words in a line.
class BadWordFilter : public DisplayFilter
{
public:
    void configure(const QStringList &words, FilterStyle style, bool wholeWords, bool matchCase);
    std::vector<FilterRange> filter(QStringView line) const override;
    // Whether `text` (any number of lines) holds a word of the list.
    bool matches(QStringView text) const { return m_active && m_regex.matchView(text).hasMatch(); }

private:
    QRegularExpression m_regex;
    FilterStyle m_style = FilterStyle::Censor;
    bool m_active = false;
};

// Hides words from a user-defined list in the display (swear words, passwords,
// ...): censored with '*' or blacked out. The file is never changed; saving
// writes the real text. Holding the reveal key shows the real text; the key is a shortcut of
// w+ ("Plugins > BadWord Filter > ..." in Preferences > Keyboard Shortcuts).
class BadWordFilterPlugin : public QObject, public Plugin
{
    Q_OBJECT
    Q_INTERFACES(wplus::Plugin)

public:
    struct Config
    {
        QStringList words;
        FilterStyle style = FilterStyle::Censor;
        bool wholeWords = true;
        bool matchCase = false;

        bool operator==(const Config &) const = default;
    };

    QString id() const override { return QStringLiteral("org.wplus.badwordfilter"); }
    QString name() const override;
    QString description() const override;
    // May be called again after shutdown() when the plugin is switched back on.
    void initialize(PluginHost &host) override;
    void shutdown() override;
    PluginSettingsPage *createSettingsPage(QWidget *parent) override;

    const Config &config() const { return m_config; }
    void setConfig(const Config &config);
    bool isRevealing() const { return m_revealing; }
    QAction *revealAction() const { return m_revealAction; } // nullptr while switched off
    PluginHost *host() const { return m_host; }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void setRevealing(bool revealing);

    // Grey inline suggestions never show a hidden word: they are dropped, since Tab
    // would insert the real text.
    struct GhostGuard : InlineSuggestionFilter
    {
        const BadWordFilter *filter = nullptr;
        void review(const InlineRequest &, const InlineCandidate &candidate, std::function<void(const QString &)> respond) override
        {
            respond(filter && filter->matches(candidate.text) ? QString() : candidate.text);
        }
    };

    PluginHost *m_host = nullptr;
    GhostGuard m_ghostGuard;
    QPointer<QAction> m_revealAction;
    BadWordFilter m_filter;
    Config m_config;
    bool m_revealing = false;
};

} // namespace wplus
