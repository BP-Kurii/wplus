#pragma once

#include "ProgressIndicator.h"

#include <wplus/PluginApi.h>

#include <QObject>
#include <QPointer>

class QStatusBar;

namespace wplus {

// One running operation with its bar in the status bar.
class ProgressTask : public QObject, public ProgressReporter
{
    Q_OBJECT

public:
    static constexpr int kFinishedHoldMs = 600; // a finished bar stays a moment at 100 %
    static constexpr int kFailedHoldMs = 6000;  // a failed bar stays red for a while

    // The bar is added to `statusBar`; the task belongs to the bar and is deleted with it.
    ProgressTask(QStatusBar *statusBar, const QString &text);

    void setText(const QString &text) override;
    void setRange(qint64 total) override;
    void setValue(qint64 value) override;
    void setFormat(Format format) override;
    void finish() override;
    void fail(const QString &message) override;

    ProgressIndicator *indicator() const { return m_indicator; }
    bool isDone() const { return m_done; }

signals:
    void done();

private:
    void close(int holdMs);

    ProgressIndicator *m_indicator;
    bool m_done = false;
};

// Creates progress bars in the status bar: only visible while something long
// runs (loading, indexing, saving, searching, plugins).
class ProgressCenter : public QObject
{
    Q_OBJECT

public:
    explicit ProgressCenter(QStatusBar *statusBar, QObject *parent = nullptr);
    // The task deletes itself after finish() or fail(); a QPointer can watch it.
    ProgressTask *begin(const QString &text);
    // Tasks that have not finished yet (the command line's "wait --idle").
    int running() const;

private:
    QStatusBar *m_statusBar;
};

} // namespace wplus
