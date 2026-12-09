#include "ProgressCenter.h"

#include "ProgressIndicator.h"

#include <QStatusBar>
#include <QTimer>

namespace wplus {

ProgressTask::ProgressTask(QStatusBar *statusBar, const QString &text)
    : m_indicator(new ProgressIndicator(statusBar))
{
    setParent(m_indicator); // deleted together with the bar (also when the window closes)
    m_indicator->setText(text);
    statusBar->addPermanentWidget(m_indicator);
    m_indicator->show();
}

void ProgressTask::setText(const QString &text)
{
    if (!m_done)
        m_indicator->setText(text);
}

void ProgressTask::setRange(qint64 total)
{
    if (!m_done)
        m_indicator->setRange(total);
}

void ProgressTask::setValue(qint64 value)
{
    if (!m_done)
        m_indicator->setValue(value);
}

void ProgressTask::setFormat(Format format)
{
    if (!m_done)
        m_indicator->setFormat(ProgressIndicator::Format(int(format)));
}

void ProgressTask::finish()
{
    if (m_done)
        return;
    if (!m_indicator->isBusy())
        m_indicator->setValue(m_indicator->total());
    close(kFinishedHoldMs);
}

void ProgressTask::fail(const QString &message)
{
    if (m_done)
        return;
    m_indicator->setFailed(message);
    close(kFailedHoldMs);
}

void ProgressTask::close(int holdMs)
{
    m_done = true;
    emit done();
    QTimer::singleShot(holdMs, m_indicator, &QObject::deleteLater); // removes it from the status bar, and this task
}

ProgressCenter::ProgressCenter(QStatusBar *statusBar, QObject *parent)
    : QObject(parent)
    , m_statusBar(statusBar)
{
}

int ProgressCenter::running() const
{
    int count = 0;
    for (const ProgressTask *task : m_statusBar->findChildren<ProgressTask *>())
        count += task->isDone() ? 0 : 1;
    return count;
}

ProgressTask *ProgressCenter::begin(const QString &text)
{
    return new ProgressTask(m_statusBar, text);
}

} // namespace wplus
