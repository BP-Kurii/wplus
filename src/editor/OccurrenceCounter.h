#pragma once

#include "editor/wplus_editor_export.h"

#include <QByteArray>
#include <QObject>
#include <QTimer>

#include <thread>
#include <vector>

namespace wplus {

class Document;

// Counts the occurrences of the selected text in the whole document: on a worker
// thread, on a snapshot, a moment after the selection or the text changed. Stops at
// kLimit ("10,000+"). The lines of the matches mark the minimap.
class WPLUS_EDITOR_EXPORT OccurrenceCounter : public QObject
{
    Q_OBJECT

public:
    static constexpr int kLimit = 10000;
    static constexpr int kDelayMs = 150;

    explicit OccurrenceCounter(Document *document, QObject *parent = nullptr);
    ~OccurrenceCounter() override;

    // The bytes to count (in the document's encoding), whole words only with `wholeWord`.
    // Empty: nothing is counted. The same needle again keeps the result.
    void setNeedle(const QByteArray &needle, bool wholeWord);
    QByteArray needle() const { return m_needle; }

    struct Result
    {
        int count = -1;             // -1: not counted (yet)
        bool capped = false;        // more than kLimit: count is kLimit
        std::vector<qint64> lines;  // lines with a match, ascending, each once
    };
    const Result &result() const { return m_result; }
    bool isCounting() const { return m_running || m_timer.isActive(); }

signals:
    void counted(); // the result changed (also to "not counted")

private:
    void start();
    void stop();
    void accept(Result result, quint64 generation);

    Document *m_document;
    QByteArray m_needle;
    bool m_wholeWord = false;
    Result m_result;
    QTimer m_timer;
    std::jthread m_thread;
    quint64 m_generation = 0;
    bool m_running = false;
};

} // namespace wplus
