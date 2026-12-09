#include "EntropyBar.h"

#include "core/Document.h"
#include "editor/HexView.h"

#include <QCoreApplication>
#include <QHelpEvent>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QThreadPool>
#include <QToolTip>

#include <algorithm>
#include <cmath>

namespace wplus {

namespace {

QString hex(qint64 value)
{
    return QStringLiteral("0x") + QString::number(value, 16).toUpper();
}

QColor mix(const QColor &a, const QColor &b, qreal t)
{
    return QColor::fromRgbF(float(a.redF() + (b.redF() - a.redF()) * t), float(a.greenF() + (b.greenF() - a.greenF()) * t),
                            float(a.blueF() + (b.blueF() - a.blueF()) * t));
}

} // namespace

EntropyBar::EntropyBar(HexView *hex)
    : QWidget(hex)
    , m_hex(hex)
{
    setObjectName(QStringLiteral("entropyBar"));
    setCursor(Qt::PointingHandCursor);
    m_timer.setSingleShot(true);
    m_timer.setInterval(kDelayMs);
    connect(&m_timer, &QTimer::timeout, this, &EntropyBar::recompute);
    Document *document = hex->document();
    connect(document, &Document::contentsChanged, this, [this] { m_timer.start(); });
    // The hex view repaints when it scrolls: the frame of the visible part follows.
    hex->viewport()->installEventFilter(this);
    // The hex view is made only when shown: compute once the event loop runs.
    QTimer::singleShot(0, this, [this] {
        if (m_stale)
            recompute();
    });
}

EntropyBar::~EntropyBar()
{
    cancel();
}

QSize EntropyBar::sizeHint() const
{
    return {std::max(10, fontMetrics().averageCharWidth() * 2), 100};
}

void EntropyBar::cancel()
{
    if (m_cancelled)
        *m_cancelled = true;
    m_cancelled.reset();
    m_computing = false;
}

void EntropyBar::recompute()
{
    cancel();
    m_timer.stop();
    m_stale = false;
    const quint64 generation = ++m_generation;
    m_cancelled = std::make_shared<std::atomic_bool>(false);
    m_computing = true;
    QPointer<EntropyBar> receiver(this);
    QThreadPool::globalInstance()->start([text = m_hex->document()->snapshot(), cancelled = m_cancelled, receiver, generation] {
        EntropyProfile profile = entropyProfile(text, kBlocks, cancelled.get());
        if (*cancelled)
            return;
        QMetaObject::invokeMethod(qApp, [receiver, generation, profile = std::move(profile)]() mutable {
            if (!receiver || receiver->m_generation != generation)
                return;
            receiver->m_profile = std::move(profile);
            receiver->m_computing = false;
            receiver->update();
        });
    });
}

float EntropyBar::entropyAt(qint64 offset) const
{
    if (m_profile.blockSize <= 0 || offset < 0)
        return -1;
    const qint64 block = offset / m_profile.blockSize;
    return block < qint64(m_profile.values.size()) ? m_profile.values[size_t(block)] : -1;
}

qint64 EntropyBar::offsetAtY(int y) const
{
    const qint64 size = m_hex->document()->size();
    if (height() <= 0 || size <= 0)
        return 0;
    return std::clamp<qint64>(qint64(double(y) / double(height()) * double(size)), 0, size - 1);
}

QColor EntropyBar::heatColor(float bits, const QColor &background)
{
    // Calm up to text and code, warm from about 6 bits, red for compressed or encrypted data.
    struct Stop
    {
        float bits;
        QColor color;
    };
    const Stop stops[] = {{0.0f, background},
                          {3.0f, QColor(0x8F, 0xA8, 0xC8)},
                          {5.5f, QColor(0x3A, 0x7B, 0xD5)},
                          {6.5f, QColor(0xE0, 0xC0, 0x40)},
                          {7.3f, QColor(0xF0, 0x80, 0x30)},
                          {7.8f, QColor(0xD0, 0x30, 0x30)}};
    if (bits <= stops[0].bits)
        return stops[0].color;
    for (size_t i = 1; i < std::size(stops); ++i)
        if (bits <= stops[i].bits)
            return mix(stops[i - 1].color, stops[i].color, (bits - stops[i - 1].bits) / (stops[i].bits - stops[i - 1].bits));
    return stops[std::size(stops) - 1].color;
}

void EntropyBar::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    const EditorTheme &theme = m_hex->theme();
    painter.fillRect(rect(), theme.gutterBackground);
    const qint64 size = m_hex->document()->size();
    const int h = height();
    if (size <= 0 || h <= 0)
        return;
    const auto &values = m_profile.values;
    if (!values.empty()) {
        const double perPixel = double(values.size()) / h;
        for (int y = 0; y < h; ++y) {
            // The highest value of the blocks in this pixel row: a small packed part stays visible.
            const size_t from = std::min(values.size() - 1, size_t(y * perPixel));
            const size_t to = std::clamp(size_t(std::ceil((y + 1) * perPixel)), from + 1, values.size());
            const float bits = *std::max_element(values.begin() + qsizetype(from), values.begin() + qsizetype(to));
            painter.fillRect(QRect(1, y, width() - 2, 1), heatColor(bits, theme.gutterBackground));
        }
    }
    // The part the hex view shows.
    const qint64 first = m_hex->topRow() * m_hex->bytesPerRow();
    const qint64 last = std::min(size, first + qint64(m_hex->visibleRows()) * m_hex->bytesPerRow());
    const int top = int(double(first) / double(size) * h);
    const int bottom = std::max(top + 3, int(double(last) / double(size) * h));
    QColor frame = theme.text;
    painter.setPen(QPen(frame, 1));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(QRect(0, top, width() - 1, std::min(h - 1, bottom) - top));
}

bool EntropyBar::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::Paint && watched == m_hex->viewport())
        update();
    return QWidget::eventFilter(watched, event);
}

void EntropyBar::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton)
        m_hex->scrollToOffset(offsetAtY(event->position().toPoint().y()));
}

void EntropyBar::mouseMoveEvent(QMouseEvent *event)
{
    if (event->buttons() & Qt::LeftButton)
        m_hex->scrollToOffset(offsetAtY(event->position().toPoint().y()));
}

void EntropyBar::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (m_stale)
        recompute();
}

bool EntropyBar::event(QEvent *event)
{
    if (event->type() == QEvent::ToolTip) {
        const auto *help = static_cast<QHelpEvent *>(event);
        const qint64 offset = offsetAtY(help->pos().y());
        const float bits = entropyAt(offset);
        QString text;
        if (bits < 0) {
            text = m_computing ? tr("Computing the entropy…") : QString();
        } else {
            const qint64 start = offset / m_profile.blockSize * m_profile.blockSize;
            const qint64 end = std::min(m_hex->document()->size(), start + m_profile.blockSize) - 1;
            text = tr("%1 to %2: entropy %3 bits per byte").arg(hex(start), hex(end), QLocale().toString(bits, 'f', 2));
            if (bits >= 7.3f)
                text += QLatin1Char('\n') + tr("Compressed or encrypted data");
            else if (bits < 1.0f)
                text += QLatin1Char('\n') + tr("Nearly one value repeated (padding)");
        }
        if (text.isEmpty())
            QToolTip::hideText();
        else
            QToolTip::showText(help->globalPos(), text, this);
        return true;
    }
    return QWidget::event(event);
}

} // namespace wplus
