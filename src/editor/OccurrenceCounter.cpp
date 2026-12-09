#include "OccurrenceCounter.h"

#include "core/Document.h"
#include "core/SearchPattern.h"
#include "core/TextSearch.h"

#include <QPointer>

namespace wplus {

OccurrenceCounter::OccurrenceCounter(Document *document, QObject *parent)
    : QObject(parent)
    , m_document(document)
{
    m_timer.setSingleShot(true);
    m_timer.setInterval(kDelayMs);
    connect(&m_timer, &QTimer::timeout, this, &OccurrenceCounter::start);
    // Edits change the count: again a moment later.
    const auto again = [this] {
        if (!m_needle.isEmpty())
            m_timer.start();
    };
    connect(m_document, &Document::textEdited, this, again);
    connect(m_document, &Document::reset, this, again);
}

OccurrenceCounter::~OccurrenceCounter()
{
    stop();
}

void OccurrenceCounter::setNeedle(const QByteArray &needle, bool wholeWord)
{
    if (needle == m_needle && wholeWord == m_wholeWord)
        return;
    m_needle = needle;
    m_wholeWord = wholeWord;
    stop();
    ++m_generation;
    const bool had = m_result.count >= 0;
    m_result = {};
    if (needle.isEmpty())
        m_timer.stop();
    else
        m_timer.start();
    if (had)
        emit counted();
}

void OccurrenceCounter::stop()
{
    if (m_thread.joinable()) {
        m_thread.request_stop();
        m_thread.join();
    }
    m_running = false;
}

void OccurrenceCounter::start()
{
    stop();
    if (m_needle.isEmpty())
        return;
    // The exact bytes (also ones that are not valid text), as an extended pattern of \xHH.
    QString pattern;
    for (const char byte : std::as_const(m_needle))
        pattern += QStringLiteral("\\x%1").arg(uchar(byte), 2, 16, QLatin1Char('0'));
    SearchQuery query;
    query.pattern = pattern;
    query.mode = SearchQuery::Mode::Extended;
    query.matchCase = true;
    query.wholeWord = m_wholeWord;
    std::optional<SearchPattern> compiled = SearchPattern::compile(query, nullptr, m_document->textEncoding());
    if (!compiled) {
        accept(Result{0, false, {}}, m_generation);
        return;
    }
    m_running = true;
    const quint64 generation = ++m_generation;
    QPointer<OccurrenceCounter> self(this);
    m_thread = std::jthread([self, generation, pattern = std::move(*compiled), text = m_document->snapshot()](std::stop_token stop) {
        Result result;
        result.count = 0;
        TextSearch::forEachMatch(text, pattern, 0, text.size(), [&](const SearchMatch &match) {
            if (result.count == kLimit) {
                result.capped = true;
                return false;
            }
            ++result.count;
            if (result.lines.empty() || result.lines.back() != match.line)
                result.lines.push_back(match.line);
            return true;
        }, 0, stop);
        if (stop.stop_requested())
            return;
        // stop() joins this thread first, so `self` cannot vanish while it runs.
        QMetaObject::invokeMethod(self, [self, result = std::move(result), generation]() mutable {
            if (self)
                self->accept(std::move(result), generation);
        }, Qt::QueuedConnection);
    });
}

void OccurrenceCounter::accept(Result result, quint64 generation)
{
    if (generation != m_generation)
        return;
    m_running = false;
    m_result = std::move(result);
    emit counted();
}

} // namespace wplus
