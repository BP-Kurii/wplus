#include "Icons.h"

#include <QApplication>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>

namespace speech {

namespace {

// A microphone in a 24x24 box, shifted by `dx`; `lines` adds three lines of text to its right.
QPixmap draw(int size, bool lines, const QColor &color)
{
    QPixmap pixmap(size, size);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(size / 24.0, size / 24.0);
    const qreal dx = lines ? -3.5 : 0.0;
    QPen pen(color, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    // The capsule.
    p.setBrush(color);
    p.drawRoundedRect(QRectF(9 + dx, 3, 6, 11), 3, 3);
    p.setBrush(Qt::NoBrush);
    // The holder around it, the stem and the foot.
    QPainterPath holder;
    holder.moveTo(6 + dx, 10.5);
    holder.cubicTo(6 + dx, 18, 18 + dx, 18, 18 + dx, 10.5);
    p.drawPath(holder);
    p.drawLine(QPointF(12 + dx, 16.5), QPointF(12 + dx, 20.5));
    p.drawLine(QPointF(8.5 + dx, 20.5), QPointF(15.5 + dx, 20.5));
    if (lines) {
        pen.setWidthF(1.6);
        p.setPen(pen);
        for (const qreal y : {6.0, 10.5, 15.0})
            p.drawLine(QPointF(17.5, y), QPointF(22.5, y));
    }
    return pixmap;
}

QIcon make(bool lines)
{
    const QPalette palette = QApplication::palette();
    QIcon icon;
    for (const int size : {16, 24, 32, 48}) {
        icon.addPixmap(draw(size, lines, palette.color(QPalette::Active, QPalette::WindowText)), QIcon::Normal);
        icon.addPixmap(draw(size, lines, palette.color(QPalette::Disabled, QPalette::WindowText)), QIcon::Disabled);
    }
    return icon;
}

} // namespace

QIcon microphoneIcon()
{
    return make(false);
}

QIcon dictationIcon()
{
    return make(true);
}

} // namespace speech
