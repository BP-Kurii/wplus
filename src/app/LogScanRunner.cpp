#include "LogScanRunner.h"

#include "app/SchemaLibrary.h"
#include "core/Document.h"
#include "core/LogStatistics.h"
#include "editor/EditorView.h"

#include <QMutexLocker>
#include <QTimer>

namespace wplus {

namespace {

constexpr qint64 kBatchBytes = 32 * 1024 * 1024; // results arrive after every 32 MB scanned
constexpr int kRestartDelayMs = 250;

} // namespace

LogScanRunner::LogScanRunner(EditorView *view, QObject *parent)
    : QObject(parent)
    , m_view(view)
    , m_restartTimer(new QTimer(this))
{
    m_restartTimer->setSingleShot(true);
    m_restartTimer->setInterval(kRestartDelayMs);
    connect(m_restartTimer, &QTimer::timeout, this, &LogScanRunner::restart);
    if (view) {
        Document *document = view->document();
        // Edits and reloads: everything again; appended data (follow mode): continue.
        const auto dirty = [this] {
            m_dirty = true;
            m_restartTimer->start();
        };
        connect(document, &Document::textEdited, this, dirty);
        connect(document, &Document::reset, this, dirty);
        connect(document, &Document::contentsChanged, this, &LogScanRunner::documentChanged);
        connect(document, &Document::indexingFinished, this, &LogScanRunner::restart);
        connect(view, &QObject::destroyed, this, &LogScanRunner::stop);
    }
}

LogScanRunner::~LogScanRunner()
{
    stop();
}

void LogScanRunner::setOptions(quint8 levels, const QByteArray &text)
{
    if (levels == m_options.levels && text == m_options.text && m_generation > 0)
        return;
    m_options.levels = levels;
    m_options.text = text;
    m_restartTimer->start();
}

void LogScanRunner::setStatistics(bool on, const QStringList &variableParts)
{
    if (on == m_withStatistics && variableParts == m_variableParts && m_generation > 0)
        return;
    m_withStatistics = on;
    m_variableParts = variableParts;
    m_restartTimer->start();
}

void LogScanRunner::setEntryRules(const QStringList &rules)
{
    if (rules == m_entryRules && m_generation > 0)
        return;
    m_entryRules = rules;
    m_restartTimer->start();
}

int LogScanRunner::percent() const
{
    return int(100 * m_state.offset / std::max<qint64>(1, m_scannedSize));
}

void LogScanRunner::chooseEntryStart()
{
    const Document *document = m_view->document();
    for (const QString &rule : m_entryRules) {
        const QString pattern = rule.section(QLatin1Char('\t'), 0, 0);
        if (document->filePath().isEmpty() || !SchemaLibrary::matchesFilePattern(pattern, document->filePath()))
            continue;
        QRegularExpression expression(rule.section(QLatin1Char('\t'), 1));
        if (!expression.isValid())
            continue;
        expression.optimize();
        m_options.entryStart = LogEntryStart::Pattern;
        m_options.pattern = expression;
        return;
    }
    m_options.pattern = {};
    m_options.entryStart = detectLogEntryStart(document->read(0, 64 * 1024));
}

void LogScanRunner::stop()
{
    m_cancel = true;
    if (m_thread.joinable())
        m_thread.join();
    m_cancel = false;
    m_done = true;
}

void LogScanRunner::restart()
{
    m_restartTimer->stop();
    stop();
    ++m_generation;
    m_dirty = false;
    m_more = false;
    m_state = {};
    m_scannedSize = 0;
    m_statistics.reset();
    if (m_withStatistics) {
        LogStatistics::Options options;
        for (const QString &part : m_variableParts) {
            QRegularExpression expression(part);
            if (expression.isValid()) {
                expression.optimize();
                options.variableParts.push_back(expression);
            }
        }
        m_statistics = std::make_shared<LogStatistics>(options);
    }
    emit restarted();
    if (!m_view || m_view->document()->isIndexing())
        return; // started again when the index is complete
    chooseEntryStart();
    scan();
}

void LogScanRunner::documentChanged()
{
    if (!m_view || m_dirty || m_generation == 0)
        return;
    if (m_view->document()->size() <= m_scannedSize)
        return; // edits come with textEdited; this is something else
    if (!m_done) {
        m_more = true;
        return;
    }
    scan();
}

void LogScanRunner::scan()
{
    if (m_thread.joinable())
        m_thread.join();
    const PieceTable text = m_view->document()->snapshot();
    m_scannedSize = text.size();
    m_done = false;
    const qint64 generation = m_generation;
    LogScanOptions options = m_options;
    options.statistics = m_statistics.get();
    LogScanState state = m_state;
    const std::shared_ptr<LogStatistics> statistics = m_statistics; // alive while the worker runs
    m_thread = std::thread([this, text, options, state, generation, statistics]() mutable {
        const qint64 end = text.size();
        while (true) {
            std::vector<LogHit> hits;
            std::vector<LogHit> pending;
            const qint64 limit = std::min(end, state.offset + kBatchBytes);
            const bool last = limit >= end;
            {
                std::unique_ptr<QMutexLocker<QMutex>> lock;
                if (statistics)
                    lock = std::make_unique<QMutexLocker<QMutex>>(&statistics->mutex());
                if (!scanLog(text, limit, last, options, state, hits, pending, m_cancel))
                    return;
            }
            QMetaObject::invokeMethod(
                this,
                [this, hits = std::move(hits), pending = std::move(pending), state, last, generation]() mutable {
                    onBatch(std::move(hits), std::move(pending), state, last, generation);
                },
                Qt::QueuedConnection);
            if (last || m_cancel)
                return;
        }
    });
}

void LogScanRunner::onBatch(std::vector<LogHit> hits, std::vector<LogHit> pending, LogScanState state, bool done,
                            qint64 generation)
{
    if (generation != m_generation)
        return;
    m_state = state;
    if (done) {
        m_done = true;
        if (m_thread.joinable())
            m_thread.join();
    }
    emit batch(hits, pending, done);
    if (done && m_more) {
        m_more = false;
        scan();
    }
}

} // namespace wplus
