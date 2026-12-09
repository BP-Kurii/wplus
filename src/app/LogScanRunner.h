#pragma once

#include "core/LogScan.h"

#include <QObject>
#include <QPointer>
#include <QStringList>

#include <atomic>
#include <memory>
#include <thread>

class QTimer;

namespace wplus {

class EditorView;
class LogStatistics;

// Runs scanLog over a view's document on a worker thread for the log filter and the log
// statistics: batch by batch, continued when data is appended (follow
// mode), from the start after edits, reloads and other options. Batches arrive on the GUI thread.
class LogScanRunner : public QObject
{
    Q_OBJECT

public:
    explicit LogScanRunner(EditorView *view, QObject *parent = nullptr);
    ~LogScanRunner() override;

    EditorView *view() const { return m_view; }
    // Levels and text of the filter; the statistics are filled too when they are on.
    void setOptions(quint8 levels, const QByteArray &text);
    void setStatistics(bool on, const QStringList &variableParts = {});
    // AppSettingsValues::logEntryRules.
    void setEntryRules(const QStringList &rules);

    const LogScanOptions &options() const { return m_options; }
    const LogScanState &state() const { return m_state; }
    std::shared_ptr<LogStatistics> statistics() const { return m_statistics; }
    bool isDone() const { return m_done; }
    qint64 scannedSize() const { return m_scannedSize; }
    int percent() const;
    void restart(); // everything again
    void stop();

signals:
    void restarted(); // the results so far are void
    // New lines of the filter, the unterminated last line (replaces the one before), done.
    void batch(const std::vector<LogHit> &hits, const std::vector<LogHit> &pending, bool done);

private:
    void scan();
    void onBatch(std::vector<LogHit> hits, std::vector<LogHit> pending, LogScanState state, bool done, qint64 generation);
    void documentChanged();
    void chooseEntryStart();

    QPointer<EditorView> m_view;
    QTimer *m_restartTimer;
    LogScanOptions m_options;
    LogScanState m_state;
    QStringList m_entryRules;
    bool m_withStatistics = false;
    QStringList m_variableParts;
    std::shared_ptr<LogStatistics> m_statistics;
    std::thread m_thread;
    std::atomic_bool m_cancel = false;
    bool m_done = true;
    bool m_more = false;     // appended while a scan ran: continue after it
    bool m_dirty = false;    // edited: scan everything again
    qint64 m_generation = 0; // batches of an older scan are dropped
    qint64 m_scannedSize = 0;
};

} // namespace wplus
