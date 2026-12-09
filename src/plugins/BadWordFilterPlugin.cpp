#include "BadWordFilterPlugin.h"

#include <QApplication>
#include <QCheckBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QKeyEvent>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QPlainTextEdit>
#include <QRadioButton>
#include <QVBoxLayout>

#include <algorithm>

namespace wplus {

// ---------------------------------------------------------------- filter

void BadWordFilter::configure(const QStringList &words, FilterStyle style, bool wholeWords, bool matchCase)
{
    QStringList list;
    for (const QString &word : words) {
        const QString trimmed = word.trimmed();
        if (!trimmed.isEmpty() && !list.contains(trimmed))
            list << trimmed;
    }
    // Longest first, so "password123" wins over "password".
    std::sort(list.begin(), list.end(), [](const QString &a, const QString &b) { return a.size() > b.size(); });
    for (QString &word : list)
        word = QRegularExpression::escape(word);

    m_style = style;
    m_active = !list.isEmpty();
    if (!m_active)
        return;
    QString pattern = QStringLiteral("(?:%1)").arg(list.join(QLatin1Char('|')));
    if (wholeWords)
        pattern = QStringLiteral("(?<![\\p{L}\\p{N}_])%1(?![\\p{L}\\p{N}_])").arg(pattern);
    QRegularExpression::PatternOptions options = QRegularExpression::UseUnicodePropertiesOption;
    if (!matchCase)
        options |= QRegularExpression::CaseInsensitiveOption;
    m_regex = QRegularExpression(pattern, options);
    m_regex.optimize();
}

std::vector<FilterRange> BadWordFilter::filter(QStringView line) const
{
    std::vector<FilterRange> ranges;
    if (!m_active)
        return ranges;
    QRegularExpressionMatchIterator it = m_regex.globalMatchView(line);
    while (it.hasNext()) {
        const QRegularExpressionMatch match = it.next();
        if (match.capturedLength() > 0)
            ranges.push_back({match.capturedStart(), match.capturedLength(), m_style});
    }
    return ranges;
}

// ---------------------------------------------------------------- settings page

namespace {

class BadWordSettingsPage : public QWidget, public PluginSettingsPage
{
    Q_OBJECT

public:
    BadWordSettingsPage(BadWordFilterPlugin *plugin, QWidget *parent)
        : QWidget(parent)
        , m_plugin(plugin)
        , m_censor(new QRadioButton(tr("Censor with * (the word length stays visible)"), this))
        , m_blackout(new QRadioButton(tr("Black out (cannot be read, not even when selected)"), this))
        , m_words(new QPlainTextEdit(this))
        , m_wholeWords(new QCheckBox(tr("Whole words only"), this))
        , m_matchCase(new QCheckBox(tr("Match case"), this))
    {
        m_censor->setObjectName(QStringLiteral("badwordCensor"));
        m_blackout->setObjectName(QStringLiteral("badwordBlackout"));
        m_words->setObjectName(QStringLiteral("badwordWords"));
        m_wholeWords->setObjectName(QStringLiteral("badwordWholeWords"));
        m_matchCase->setObjectName(QStringLiteral("badwordMatchCase"));
        m_words->setPlaceholderText(tr("One word or phrase per line, e.g. swear words or passwords"));

        auto *style = new QGroupBox(tr("Display"), this);
        auto *styleLayout = new QVBoxLayout(style);
        styleLayout->addWidget(m_censor);
        styleLayout->addWidget(m_blackout);

        auto *words = new QGroupBox(tr("Words"), this);
        auto *wordsLayout = new QVBoxLayout(words);
        wordsLayout->addWidget(m_words);
        wordsLayout->addWidget(m_wholeWords);
        wordsLayout->addWidget(m_matchCase);

        // The key is a shortcut of w+: the same as in Preferences > Keyboard Shortcuts.
        auto *reveal = new QGroupBox(tr("Show the real text"), this);
        auto *revealLayout = new QFormLayout(reveal);
        if (plugin->host() && plugin->revealAction()) {
            QWidget *key = plugin->host()->createShortcutEdit(plugin->revealAction(), reveal);
            key->setObjectName(QStringLiteral("badwordRevealKey"));
            revealLayout->addRow(tr("Hold down:"), key);
            auto *where = new QLabel(tr("Also under Keyboard Shortcuts (Plugins)."), reveal);
            where->setWordWrap(true);
            revealLayout->addRow(QString(), where);
        }

        auto *note = new QLabel(tr("The filter only changes the display. The file is never changed, and saving "
                                   "writes the real text. Copying copies the real text."),
                                this);
        note->setWordWrap(true);

        auto *layout = new QVBoxLayout(this);
        layout->addWidget(style);
        layout->addWidget(words, 1);
        layout->addWidget(reveal);
        layout->addWidget(note);

        const BadWordFilterPlugin::Config &config = plugin->config();
        (config.style == FilterStyle::Blackout ? m_blackout : m_censor)->setChecked(true);
        m_words->setPlainText(config.words.join(QLatin1Char('\n')));
        m_wholeWords->setChecked(config.wholeWords);
        m_matchCase->setChecked(config.matchCase);
    }

    QWidget *widget() override { return this; }

    void apply() override
    {
        BadWordFilterPlugin::Config config;
        config.style = m_blackout->isChecked() ? FilterStyle::Blackout : FilterStyle::Censor;
        config.words = m_words->toPlainText().split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        config.wholeWords = m_wholeWords->isChecked();
        config.matchCase = m_matchCase->isChecked();
        m_plugin->setConfig(config);
    }

private:
    BadWordFilterPlugin *m_plugin;
    QRadioButton *m_censor;
    QRadioButton *m_blackout;
    QPlainTextEdit *m_words;
    QCheckBox *m_wholeWords;
    QCheckBox *m_matchCase;
};

} // namespace

// ---------------------------------------------------------------- plugin

QString BadWordFilterPlugin::name() const
{
    return tr("BadWord Filter");
}

QString BadWordFilterPlugin::description() const
{
    return tr("Hides words from your own list in the display, for example swear words or passwords: censored with "
              "* or blacked out. The file itself is not changed.");
}

void BadWordFilterPlugin::initialize(PluginHost &host)
{
    m_host = &host;
    Config config;
    config.words = host.value(QStringLiteral("words")).toStringList();
    config.style = host.value(QStringLiteral("style")).toString() == QLatin1String("blackout") ? FilterStyle::Blackout
                                                                                               : FilterStyle::Censor;
    config.wholeWords = host.value(QStringLiteral("wholeWords"), true).toBool();
    config.matchCase = host.value(QStringLiteral("matchCase"), false).toBool();
    m_config = config;
    m_filter.configure(config.words, config.style, config.wholeWords, config.matchCase);
    host.addDisplayFilter(&m_filter);
    m_ghostGuard.filter = &m_filter;
    host.addInlineSuggestionFilter(&m_ghostGuard);
    // The reveal key is a shortcut of w+, so it is listed with the others and does not clash
    // with a command's shortcut unnoticed. Before, the plugin kept it as "revealKey":
    // a key chosen there stays the default.
    const QKeySequence key = QKeySequence::fromString(host.value(QStringLiteral("revealKey"), QStringLiteral("F12")).toString(),
                                                      QKeySequence::PortableText);
    m_revealAction = host.addShortcut(QStringLiteral("reveal"), tr("Show the Real Text (Hold Down)"), key);
    connect(m_revealAction, &QAction::triggered, this, [this] { setRevealing(true); });
    // The key's release, and its press where w+'s shortcuts do not work (dialogs).
    qApp->installEventFilter(this);
}

void BadWordFilterPlugin::shutdown()
{
    if (qApp)
        qApp->removeEventFilter(this);
    if (m_host) {
        setRevealing(false);
        m_host->removeDisplayFilter(&m_filter);
        m_host->removeInlineSuggestionFilter(&m_ghostGuard);
        // m_host stays valid: settings changed while switched off are still saved.
    }
}

PluginSettingsPage *BadWordFilterPlugin::createSettingsPage(QWidget *parent)
{
    return new BadWordSettingsPage(this, parent);
}

void BadWordFilterPlugin::setConfig(const Config &config)
{
    m_config = config;
    m_filter.configure(config.words, config.style, config.wholeWords, config.matchCase);
    if (!m_host)
        return;
    m_host->setValue(QStringLiteral("words"), config.words);
    m_host->setValue(QStringLiteral("style"),
                     config.style == FilterStyle::Blackout ? QStringLiteral("blackout") : QStringLiteral("censor"));
    m_host->setValue(QStringLiteral("wholeWords"), config.wholeWords);
    m_host->setValue(QStringLiteral("matchCase"), config.matchCase);
    m_host->refreshDisplay();
}

void BadWordFilterPlugin::setRevealing(bool revealing)
{
    if (revealing == m_revealing)
        return;
    m_revealing = revealing;
    if (m_host)
        m_host->setDisplayFiltersSuspended(revealing);
}

bool BadWordFilterPlugin::eventFilter(QObject *watched, QEvent *event)
{
    switch (event->type()) {
    case QEvent::KeyPress:
    case QEvent::KeyRelease: {
        const QKeySequence reveal = m_revealAction ? m_revealAction->shortcut() : QKeySequence();
        if (reveal.isEmpty())
            break;
        if (qobject_cast<QKeySequenceEdit *>(QApplication::focusWidget()))
            break; // a shortcut is being entered: the key is meant for the field
        auto *key = static_cast<QKeyEvent *>(event);
        const QKeyCombination combination = reveal[0];
        if (key->key() != combination.key())
            break;
        if (event->type() == QEvent::KeyPress) {
            if (key->modifiers() != combination.keyboardModifiers())
                break;
            if (!key->isAutoRepeat())
                setRevealing(true);
        } else if (!key->isAutoRepeat()) {
            setRevealing(false);
        }
        return true; // the reveal key does nothing else
    }
    case QEvent::ApplicationDeactivate:
    case QEvent::WindowDeactivate:
        setRevealing(false); // never stay revealed when the key is released elsewhere
        break;
    default:
        break;
    }
    return QObject::eventFilter(watched, event);
}

} // namespace wplus

#include "BadWordFilterPlugin.moc"
