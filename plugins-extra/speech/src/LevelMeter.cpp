#include "LevelMeter.h"

#include <QPainter>

#include <algorithm>
#include <cmath>

namespace speech {

namespace {

constexpr float kFloorDb = -60.0f;

float toBar(float peak)
{
    if (peak <= 0.0f)
        return 0.0f;
    const float db = 20.0f * std::log10(peak);
    return std::clamp((db - kFloorDb) / -kFloorDb, 0.0f, 1.0f);
}

} // namespace

LevelMeter::LevelMeter(QWidget *parent)
    : QWidget(parent)
{
    setToolTip(tr("Microphone level (green: heard as speech)"));
}

namespace {
int barWidth(const QFontMetrics &metrics) { return metrics.height() * 5; }
} // namespace

QSize LevelMeter::sizeHint() const
{
    const int text = m_text.isEmpty() ? 0 : fontMetrics().horizontalAdvance(m_text) + fontMetrics().height() / 2;
    return {text + barWidth(fontMetrics()), fontMetrics().height()};
}

void LevelMeter::setText(const QString &text)
{
    if (text == m_text)
        return;
    m_text = text;
    updateGeometry();
    update();
}

void LevelMeter::reset()
{
    m_shown = m_hold = 0.0f;
    m_holdTicks = 0;
    m_speech = false;
    update();
}

void LevelMeter::setLevel(float peak, bool speech)
{
    const float bar = toBar(peak);
    m_shown = std::max(bar, m_shown - 0.05f); // rises at once, falls slowly
    if (bar >= m_hold) {
        m_hold = bar;
        m_holdTicks = 20;
    } else if (--m_holdTicks <= 0) {
        m_hold = std::max(m_shown, m_hold - 0.02f);
    }
    m_speech = speech;
    update();
}

void LevelMeter::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    const QColor text = palette().color(QPalette::WindowText);
    QRect bar = rect();
    if (!m_text.isEmpty()) {
        painter.setPen(text);
        const int width = fontMetrics().horizontalAdvance(m_text);
        painter.drawText(QRect(0, 0, width, height()), Qt::AlignVCenter | Qt::AlignLeft, m_text);
        bar.setLeft(width + fontMetrics().height() / 2);
    }
    const QRect frame = bar.adjusted(1, 3, -2, -3);
    QColor border = text;
    border.setAlphaF(0.35f);
    painter.setPen(border);
    painter.drawRect(frame);
    const QRect inside = frame.adjusted(1, 1, 0, 0);
    const QColor fill = m_speech ? QColor(0x3c, 0xb3, 0x4a) : QColor(0x8a, 0x8a, 0x8a);
    painter.fillRect(QRect(inside.topLeft(), QSize(int(inside.width() * m_shown), inside.height())), fill);
    if (m_hold > 0.0f) {
        const int x = inside.left() + int((inside.width() - 1) * m_hold);
        painter.fillRect(QRect(x, inside.top(), 1, inside.height()), m_hold > 0.97f ? QColor(Qt::red) : text);
    }
}

} // namespace speech
