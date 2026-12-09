#include "ZoomControl.h"

#include <QApplication>
#include <QMenu>
#include <QMouseEvent>
#include <QSignalBlocker>
#include <QSlider>
#include <QStyleHints>
#include <QWidgetAction>

namespace wplus {

ZoomControl::ZoomControl(int minimum, int maximum, QWidget *parent)
    : QLabel(parent)
    , m_popup(new QMenu(this))
    , m_slider(new QSlider(Qt::Horizontal))
{
    setToolTip(tr("Zoom: click to adjust, double-click to reset to 100 %"));
    setCursor(Qt::PointingHandCursor);
    setContentsMargins(8, 0, 8, 0);

    m_slider->setRange(minimum, maximum);
    m_slider->setSingleStep(10);
    m_slider->setPageStep(10);
    m_slider->setMinimumWidth(160);
    m_slider->setTickPosition(QSlider::TicksBelow);
    m_slider->setTickInterval(50);
    connect(m_slider, &QSlider::valueChanged, this, &ZoomControl::zoomRequested);

    auto *action = new QWidgetAction(m_popup);
    action->setDefaultWidget(m_slider);
    m_popup->addAction(action);

    m_singleClick.setSingleShot(true);
    m_singleClick.setInterval(QApplication::styleHints()->mouseDoubleClickInterval());
    connect(&m_singleClick, &QTimer::timeout, this, &ZoomControl::showSlider);

    setZoom(100);
}

void ZoomControl::setZoom(int percent)
{
    setText(tr("%1 %").arg(percent));
    const QSignalBlocker blocker(m_slider);
    m_slider->setValue(percent);
}

void ZoomControl::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton)
        m_singleClick.start();
}

void ZoomControl::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return;
    m_singleClick.stop();
    emit zoomRequested(100);
}

void ZoomControl::showSlider()
{
    const QSize size = m_popup->sizeHint();
    m_popup->popup(mapToGlobal(QPoint(width() - size.width(), -size.height())));
}

} // namespace wplus
