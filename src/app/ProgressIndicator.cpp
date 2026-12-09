#include "ProgressIndicator.h"

#include <QLinearGradient>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>

#include <cmath>

namespace wplus {

namespace {

// Colors: a calm blue-to-teal gradient, red-to-orange for errors.
const QColor kStart = QColor::fromRgb(0x3B82F6);
const QColor kEnd = QColor::fromRgb(0x06B6D4);
const QColor kFailedStart = QColor::fromRgb(0xDC2626);
const QColor kFailedEnd = QColor::fromRgb(0xF97316);
constexpr int kBandPeriodMs = 1400; // one pass of the busy band

} // namespace

ProgressIndicator::ProgressIndicator(QWidget *parent)
    : QWidget(parent)
    , m_animation(new QTimer(this))
{
    m_animation->setInterval(16);
    connect(m_animation, &QTimer::timeout, this, qOverload<>(&QWidget::update));
    m_clock.start();
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

void ProgressIndicator::setText(const QString &text)
{
    m_text = text;
    update();
}

void ProgressIndicator::setRange(qint64 total)
{
    m_total = total;
    m_value = std::clamp<qint64>(m_value, 0, std::max<qint64>(0, total));
    updateAnimation();
    update();
}

void ProgressIndicator::setValue(qint64 value)
{
    m_value = m_total > 0 ? std::clamp<qint64>(value, 0, m_total) : value;
    update();
}

void ProgressIndicator::setFormat(Format format)
{
    m_format = format;
    update();
}

void ProgressIndicator::setFailed(const QString &message)
{
    m_failed = true;
    setToolTip(message);
    updateAnimation();
    update();
}

QString ProgressIndicator::valueText() const
{
    if (m_format == Format::Percent && m_total > 0)
        return QStringLiteral("%1 %").arg(m_value * 100 / m_total);
    if (m_format == Format::Count)
        return m_total > 0 ? QStringLiteral("%1 / %2").arg(QLocale().toString(m_value), QLocale().toString(m_total))
                           : QLocale().toString(m_value);
    return {};
}

QString ProgressIndicator::label() const
{
    const QString value = valueText();
    if (m_text.isEmpty())
        return value;
    return value.isEmpty() ? m_text : m_text + QStringLiteral("  ") + value;
}

QSize ProgressIndicator::sizeHint() const
{
    const QFontMetrics metrics = fontMetrics();
    const int text = std::min(metrics.horizontalAdvance(m_text), 260);
    // The value takes the width of its widest form, so the bar does not jump while counting.
    const int value = m_format == Format::None ? 0 : metrics.horizontalAdvance(QStringLiteral("100 %")) + 8;
    return {(text > 0 ? text + 8 : 0) + kBarWidth + (value > 0 ? value : 0) + 8, metrics.height() + 4};
}

void ProgressIndicator::updateAnimation()
{
    const bool animate = isVisible() && isBusy() && !m_failed;
    if (animate && !m_animation->isActive())
        m_animation->start();
    else if (!animate)
        m_animation->stop();
}

void ProgressIndicator::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    updateAnimation();
}

void ProgressIndicator::hideEvent(QHideEvent *event)
{
    QWidget::hideEvent(event);
    updateAnimation(); // no timer while hidden
}

void ProgressIndicator::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QFontMetrics metrics = fontMetrics();
    const QColor textColor = m_failed ? kFailedStart : palette().color(QPalette::WindowText);

    // Layout: [text] [slim bar] [value]
    const QString value = valueText();
    const int valueWidth = value.isEmpty() ? 0 : metrics.horizontalAdvance(value) + 8;
    const int barWidth = std::min(kBarWidth, std::max(40, width() - valueWidth - 8));
    const int textWidth = std::max(0, width() - barWidth - valueWidth - 12);
    QRect area = rect().adjusted(4, 0, -4, 0);
    if (textWidth > 0 && !m_text.isEmpty()) {
        painter.setPen(textColor);
        painter.drawText(QRect(area.left(), area.top(), textWidth, area.height()), Qt::AlignVCenter | Qt::AlignLeft,
                         metrics.elidedText(m_text, Qt::ElideMiddle, textWidth));
    }
    const qreal barHeight = 6;
    const QRectF bar(area.right() - valueWidth - barWidth, (height() - barHeight) / 2, barWidth, barHeight);
    if (valueWidth > 0) {
        painter.setPen(textColor);
        painter.drawText(QRectF(bar.right() + 8, area.top(), valueWidth - 8, area.height()),
                         Qt::AlignVCenter | Qt::AlignRight, value);
    }

    // The bar: a soft track, a gradient fill (or a gliding band), a light top edge.
    QPainterPath track;
    track.addRoundedRect(bar, barHeight / 2, barHeight / 2);
    painter.fillPath(track, palette().color(QPalette::Window).darker(115));

    const QColor start = m_failed ? kFailedStart : kStart;
    const QColor end = m_failed ? kFailedEnd : kEnd;
    QRectF fill;
    if (m_failed) {
        fill = bar;
    } else if (isBusy()) {
        const qreal phase = qreal(m_clock.elapsed() % kBandPeriodMs) / kBandPeriodMs;
        const qreal band = bar.width() * 0.4;
        fill = QRectF(bar.left() - band + phase * (bar.width() + band), bar.top(), band, bar.height()).intersected(bar);
    } else if (m_total > 0) {
        fill = QRectF(bar.left(), bar.top(), bar.width() * qreal(m_value) / qreal(m_total), bar.height());
    }
    if (fill.isEmpty())
        return;
    QLinearGradient gradient(bar.topLeft(), bar.topRight());
    gradient.setColorAt(0, start);
    gradient.setColorAt(1, end);
    if (isBusy() && !m_failed) { // a band with soft ends
        gradient = QLinearGradient(fill.topLeft(), fill.topRight());
        gradient.setColorAt(0, QColor(start.red(), start.green(), start.blue(), 0));
        gradient.setColorAt(0.5, start);
        gradient.setColorAt(1, QColor(end.red(), end.green(), end.blue(), 0));
    }
    painter.save();
    painter.setClipPath(track);
    QPainterPath filled;
    filled.addRoundedRect(fill, barHeight / 2, barHeight / 2);
    painter.fillPath(filled, gradient);
    QLinearGradient shine(bar.topLeft(), bar.bottomLeft());
    shine.setColorAt(0, QColor(255, 255, 255, 90));
    shine.setColorAt(0.6, QColor(255, 255, 255, 0));
    painter.fillPath(filled, shine);
    painter.restore();
}

} // namespace wplus
