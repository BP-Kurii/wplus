#include "TextPredictionPlugin.h"
#include "SimpleSettingsPage.h"

#include <QCheckBox>
#include <QFormLayout>
#include <QHash>
#include <QLabel>
#include <QPointer>
#include <QSpinBox>
#include <QThreadPool>
#include <QVBoxLayout>

#include <algorithm>

namespace wplus {

namespace {

bool isWordChar(QChar c)
{
    return c.isLetterOrNumber() || c == QLatin1Char('_');
}

bool isBlank(QChar c)
{
    return c == QLatin1Char(' ') || c == QLatin1Char('\t');
}

// The words of a text, how often each occurs and which word followed which (only when nothing
// but blanks stood between them: a phrase, not across punctuation or lines).
struct Model
{
    QHash<QString, int> words;
    QHash<QString, QHash<QString, int>> next; // by the lower-case previous word

    explicit Model(QStringView text)
    {
        QString previous;
        qsizetype i = 0;
        const qsizetype n = text.size();
        while (i < n) {
            if (!isWordChar(text[i])) {
                // Anything but blanks between two words breaks the phrase.
                if (!isBlank(text[i]))
                    previous.clear();
                ++i;
                continue;
            }
            const qsizetype start = i;
            while (i < n && isWordChar(text[i]))
                ++i;
            const QString word = text.sliced(start, i - start).toString();
            ++words[word];
            if (!previous.isEmpty())
                ++next[previous.toLower()][word];
            previous = word;
        }
    }
};

} // namespace

QString TextPredictionPlugin::name() const
{
    return tr("Text Prediction");
}

QString TextPredictionPlugin::description() const
{
    return tr("Grey suggestions from the document itself: completes words and offers the words that usually follow, "
              "learned from the text you write. Works locally, without any network.");
}

QString TextPredictionPlugin::predict(QStringView text, QStringView after, int minCount)
{
    if (!after.isEmpty() && isWordChar(after.front()))
        return {}; // inside a word
    minCount = std::max(1, minCount);
    // The word being typed, and the word before it (with only blanks between).
    qsizetype start = text.size();
    while (start > 0 && isWordChar(text[start - 1]))
        --start;
    const QStringView prefix = text.sliced(start);
    qsizetype blanks = start;
    while (blanks > 0 && isBlank(text[blanks - 1]))
        --blanks;
    qsizetype previousStart = blanks;
    while (previousStart > 0 && isWordChar(text[previousStart - 1]))
        --previousStart;
    const QString previous = text.sliced(previousStart, blanks - previousStart).toString().toLower();
    if (prefix.isEmpty() && (previous.isEmpty() || start - blanks != 1))
        return {}; // next words only right after "word "
    if (!prefix.isEmpty() && prefix.size() < 2)
        return {};
    const Model model(text.first(start)); // without the word being typed

    if (!prefix.isEmpty()) {
        // The word with this start the document uses most, first those that followed the previous word.
        const QHash<QString, int> followers = model.next.value(previous);
        QString best;
        qint64 bestScore = 0;
        for (auto it = model.words.cbegin(); it != model.words.cend(); ++it) {
            const QString &word = it.key();
            if (word.size() <= prefix.size() || it.value() < minCount || !word.startsWith(prefix, Qt::CaseInsensitive))
                continue;
            const qint64 score = qint64(followers.value(word)) * 1000 + it.value();
            if (score > bestScore || (score == bestScore && word < best)) {
                bestScore = score;
                best = word;
            }
        }
        return best.isEmpty() ? QString() : best.mid(prefix.size());
    }

    // The words that followed it, as long as one of them clearly leads (at most four).
    QStringList out;
    QString current = previous;
    for (int step = 0; step < 4; ++step) {
        const QHash<QString, int> followers = model.next.value(current);
        QString best;
        int bestCount = 0;
        int total = 0;
        for (auto it = followers.cbegin(); it != followers.cend(); ++it) {
            total += it.value();
            if (it.value() > bestCount || (it.value() == bestCount && it.key() < best)) {
                bestCount = it.value();
                best = it.key();
            }
        }
        if (best.isEmpty() || bestCount < minCount || bestCount * 2 <= total || out.contains(best))
            break;
        out << best;
        current = best.toLower();
    }
    return out.join(QLatin1Char(' '));
}

void TextPredictionPlugin::suggest(const InlineRequest &request, std::function<void(const QString &)> respond)
{
    const bool wanted = request.formatId.isEmpty() || (request.formatId == QLatin1String("markdown") ? m_options.markdown
                                                                                                    : m_options.otherFormats);
    if (!wanted || !m_host) {
        respond({});
        return;
    }
    // The document up to the caret (more than the request's 8 KB), the rest of the line after it.
    QString text = request.before;
    if (EditorAccess *editor = m_host->activeEditor()) {
        const qint64 caret = editor->caretPosition();
        const qint64 from = std::max<qint64>(0, caret - kMaxText * 2);
        text = editor->decodeText(editor->textReader()(from, caret - from));
        if (!text.endsWith(request.before.right(64)))
            text = request.before; // another editor than the one that asks
    }
    if (text.size() > kMaxText)
        text = text.right(kMaxText);
    QString after = request.after;
    if (const qsizetype end = after.indexOf(QLatin1Char('\n')); end >= 0)
        after.truncate(end);
    const int minCount = m_options.minCount;
    // Counting a large text takes a moment: on a worker, the answer on the GUI thread.
    QPointer<TextPredictionPlugin> self(this);
    QThreadPool::globalInstance()->start([self, text = std::move(text), after = std::move(after), minCount, respond = std::move(respond)] {
        const QString suggestion = predict(text, after, minCount);
        QMetaObject::invokeMethod(qApp, [self, suggestion, respond] {
            if (self)
                respond(suggestion);
        }, Qt::QueuedConnection);
    });
}

void TextPredictionPlugin::initialize(PluginHost &host)
{
    m_host = &host;
    Options options;
    options.markdown = host.value(QStringLiteral("markdown"), options.markdown).toBool();
    options.otherFormats = host.value(QStringLiteral("otherFormats"), options.otherFormats).toBool();
    options.minCount = std::clamp(host.value(QStringLiteral("minCount"), options.minCount).toInt(), 1, 20);
    m_options = options;
    host.addInlineSuggestionProvider(this);
}

void TextPredictionPlugin::shutdown()
{
    if (m_host)
        m_host->removeInlineSuggestionProvider(this);
}

void TextPredictionPlugin::setOptions(const Options &options)
{
    m_options = options;
    if (!m_host)
        return;
    m_host->setValue(QStringLiteral("markdown"), options.markdown);
    m_host->setValue(QStringLiteral("otherFormats"), options.otherFormats);
    m_host->setValue(QStringLiteral("minCount"), options.minCount);
}

PluginSettingsPage *TextPredictionPlugin::createSettingsPage(QWidget *parent)
{
    auto *page = new SimpleSettingsPage(parent);
    auto *markdown = new QCheckBox(tr("Also in Markdown"), page);
    markdown->setObjectName(QStringLiteral("predictionMarkdown"));
    markdown->setChecked(m_options.markdown);
    auto *others = new QCheckBox(tr("Also in other formats, where they have no suggestion of their own"), page);
    others->setObjectName(QStringLiteral("predictionOtherFormats"));
    others->setChecked(m_options.otherFormats);
    auto *count = new QSpinBox(page);
    count->setObjectName(QStringLiteral("predictionMinCount"));
    count->setRange(1, 20);
    count->setValue(m_options.minCount);
    count->setSuffix(tr(" times"));
    auto *form = new QFormLayout;
    form->addRow(tr("A word or phrase must occur at least:"), count);
    auto *note = new QLabel(tr("Suggestions come from the words of the document itself and stay on this computer. Tab inserts "
                               "the grey text, Ctrl+Right only its next word. In plain text they always come; switch the "
                               "plugin off under Plugins to have none."),
                            page);
    note->setWordWrap(true);
    auto *layout = new QVBoxLayout(page);
    layout->addWidget(markdown);
    layout->addWidget(others);
    layout->addLayout(form);
    layout->addWidget(note);
    layout->addStretch();
    page->onApply([this, markdown, others, count] { setOptions({markdown->isChecked(), others->isChecked(), count->value()}); });
    return page;
}

} // namespace wplus
