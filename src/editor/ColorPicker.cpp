#include "ColorPicker.h"

#include <QDialogButtonBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRadioButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace wplus {

namespace {

constexpr int kFieldSize = 256;
constexpr size_t kRecent = 12;
constexpr int kSwatch = 22; // a recent color

using Hsv = ColorPicker::Hsv;
using Channel = ColorPicker::Channel;

QRgb hsvToRgb(double h, double s, double v)
{
    h = std::fmod(h, 360.0);
    if (h < 0)
        h += 360;
    const double c = v * s;
    const double x = c * (1 - std::fabs(std::fmod(h / 60.0, 2.0) - 1));
    const double m = v - c;
    double r = 0, g = 0, b = 0;
    switch (int(h / 60.0)) {
    case 0: r = c; g = x; break;
    case 1: r = x; g = c; break;
    case 2: g = c; b = x; break;
    case 3: g = x; b = c; break;
    case 4: r = x; b = c; break;
    default: r = c; b = x; break;
    }
    return qRgb(int(std::lround((r + m) * 255)), int(std::lround((g + m) * 255)), int(std::lround((b + m) * 255)));
}

// A checkerboard behind colors with alpha.
void paintChecker(QPainter &painter, const QRect &rect, int cell = 6)
{
    painter.save();
    painter.setClipRect(rect);
    painter.fillRect(rect, Qt::white);
    for (int y = rect.top(); y <= rect.bottom(); y += cell)
        for (int x = rect.left(); x <= rect.right(); x += cell)
            if (((x - rect.left()) / cell + (y - rect.top()) / cell) % 2)
                painter.fillRect(x, y, cell, cell, QColor(204, 204, 204));
    painter.restore();
}

QColor frameColor(const QWidget *widget)
{
    return widget->palette().color(QPalette::Mid);
}

} // namespace

// The square: the two channels that are not the bar's.
class ColorField : public QWidget
{
public:
    explicit ColorField(ColorPicker *picker)
        : QWidget(picker)
        , m_picker(picker)
    {
        setObjectName(QStringLiteral("colorField"));
        setFixedSize(kFieldSize + 2, kFieldSize + 2);
        setCursor(Qt::CrossCursor);
        setToolTip(ColorPicker::tr("The two channels that are not chosen with the radio buttons"));
    }
    void invalidate()
    {
        m_image = {};
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        if (m_image.isNull())
            render();
        QPainter painter(this);
        painter.drawImage(1, 1, m_image);
        painter.setPen(frameColor(this));
        painter.drawRect(rect().adjusted(0, 0, -1, -1));
        const auto [x, y] = axes();
        const QPointF centre(1 + m_picker->channelValue(x) * (kFieldSize - 1), 1 + (1 - m_picker->channelValue(y)) * (kFieldSize - 1));
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(Qt::black, 1.5));
        painter.drawEllipse(centre, 6, 6);
        painter.setPen(QPen(Qt::white, 1.5));
        painter.drawEllipse(centre, 4.5, 4.5);
    }
    void mousePressEvent(QMouseEvent *event) override { pick(event->position()); }
    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (event->buttons() & Qt::LeftButton)
            pick(event->position());
    }

private:
    // The field's x and y channels, as in Photoshop.
    std::pair<int, int> axes() const
    {
        switch (m_picker->channel()) {
        case Channel::Hue: return {int(Channel::Saturation), int(Channel::Brightness)};
        case Channel::Saturation: return {int(Channel::Hue), int(Channel::Brightness)};
        case Channel::Brightness: return {int(Channel::Hue), int(Channel::Saturation)};
        case Channel::Red: return {int(Channel::Blue), int(Channel::Green)};
        case Channel::Green: return {int(Channel::Blue), int(Channel::Red)};
        case Channel::Blue: return {int(Channel::Red), int(Channel::Green)};
        }
        return {0, 0};
    }
    void pick(const QPointF &at)
    {
        const auto [x, y] = axes();
        const double vx = std::clamp((at.x() - 1) / (kFieldSize - 1), 0.0, 1.0);
        const double vy = std::clamp(1 - (at.y() - 1) / (kFieldSize - 1), 0.0, 1.0);
        // Both at once: through RGB or HSV as the channels are.
        if (x >= int(Channel::Red)) {
            QColor c = m_picker->color();
            const auto set = [&](int channel, double value) {
                const int v = int(std::lround(value * 255));
                if (channel == int(Channel::Red))
                    c.setRed(v);
                else if (channel == int(Channel::Green))
                    c.setGreen(v);
                else
                    c.setBlue(v);
            };
            set(x, vx);
            set(y, vy);
            m_picker->setRgb(c.red(), c.green(), c.blue(), m_picker->channelValue(ColorPicker::kAlpha));
        } else {
            Hsv hsv = m_picker->m_hsv;
            const auto set = [&](int channel, double value) {
                if (channel == int(Channel::Hue))
                    hsv.h = std::min(359.999, value * 360);
                else if (channel == int(Channel::Saturation))
                    hsv.s = value;
                else
                    hsv.v = value;
            };
            set(x, vx);
            set(y, vy);
            m_picker->setHsv(hsv, m_picker->channelValue(ColorPicker::kAlpha));
        }
    }
    void render()
    {
        m_image = QImage(kFieldSize, kFieldSize, QImage::Format_RGB32);
        const auto [x, y] = axes();
        for (int py = 0; py < kFieldSize; ++py) {
            auto *line = reinterpret_cast<QRgb *>(m_image.scanLine(py));
            const double vy = 1 - py / double(kFieldSize - 1);
            const QColor row = m_picker->colorWith(y, vy);
            for (int px = 0; px < kFieldSize; ++px) {
                const double vx = px / double(kFieldSize - 1);
                if (x >= int(Channel::Red)) {
                    QColor c = row;
                    const int v = int(vx * 255);
                    if (x == int(Channel::Red))
                        c.setRed(v);
                    else if (x == int(Channel::Green))
                        c.setGreen(v);
                    else
                        c.setBlue(v);
                    line[px] = c.rgb();
                } else {
                    Hsv hsv = m_picker->m_hsv;
                    const auto set = [&](int channel, double value) {
                        if (channel == int(Channel::Hue))
                            hsv.h = value * 360;
                        else if (channel == int(Channel::Saturation))
                            hsv.s = value;
                        else
                            hsv.v = value;
                    };
                    set(x, vx);
                    set(y, vy);
                    line[px] = hsvToRgb(hsv.h, hsv.s, hsv.v);
                }
            }
        }
    }

    ColorPicker *m_picker;
    QImage m_image;
};

// A slider for one channel (or alpha): the channel's gradient for the current color, a marker
// at its value; a click or drag sets it, the wheel and the arrow keys step it.
class ChannelSlider : public QWidget
{
public:
    ChannelSlider(ColorPicker *picker, int channel, Qt::Orientation orientation)
        : QWidget(picker)
        , m_picker(picker)
        , m_channel(channel)
        , m_orientation(orientation)
    {
        setFocusPolicy(Qt::StrongFocus);
        setCursor(Qt::PointingHandCursor);
        if (orientation == Qt::Vertical) {
            setFixedSize(32, kFieldSize + 2);
        } else {
            setMinimumWidth(120);
            setFixedHeight(20);
            setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        }
    }
    void setChannel(int channel)
    {
        m_channel = channel;
        update();
    }
    int channel() const { return m_channel; }

protected:
    QRect track() const
    {
        return m_orientation == Qt::Vertical ? QRect(7, 1, width() - 14, height() - 2) : QRect(6, 3, width() - 12, height() - 9);
    }
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        const QRect t = track();
        const bool vertical = m_orientation == Qt::Vertical;
        const int length = vertical ? t.height() : t.width();
        if (length <= 1)
            return;
        if (m_channel == ColorPicker::kAlpha)
            paintChecker(painter, t, 5);
        QImage gradient(vertical ? 1 : length, vertical ? length : 1, QImage::Format_ARGB32);
        for (int i = 0; i < length; ++i) {
            double value = i / double(length - 1);
            if (vertical)
                value = 1 - value; // top is the most
            QColor c = m_picker->colorWith(m_channel, value);
            if (m_channel == int(Channel::Hue)) // the hues stay visible on grey and black
                c = QColor::fromRgb(hsvToRgb(value * 360, std::max(0.6, m_picker->channelValue(int(Channel::Saturation))),
                                             std::max(0.7, m_picker->channelValue(int(Channel::Brightness)))));
            if (m_channel != ColorPicker::kAlpha)
                c.setAlpha(255);
            gradient.setPixel(vertical ? 0 : i, vertical ? i : 0, c.rgba());
        }
        painter.drawImage(t, gradient);
        painter.setPen(frameColor(this));
        painter.drawRect(t.adjusted(0, 0, -1, -1));
        // The marker: triangles on both sides (vertical) or below (horizontal), and a line.
        painter.setRenderHint(QPainter::Antialiasing);
        const double value = m_picker->channelValue(m_channel);
        const QColor ink = palette().color(hasFocus() ? QPalette::Highlight : QPalette::WindowText);
        painter.setPen(Qt::NoPen);
        painter.setBrush(ink);
        if (vertical) {
            const qreal y = t.top() + (1 - value) * (t.height() - 1);
            painter.drawPolygon(QPolygonF{QPointF(0, y - 5), QPointF(6, y), QPointF(0, y + 5)});
            painter.drawPolygon(QPolygonF{QPointF(width(), y - 5), QPointF(width() - 6, y), QPointF(width(), y + 5)});
            painter.setPen(QPen(Qt::white, 1));
            painter.drawLine(QPointF(t.left(), y), QPointF(t.right(), y));
        } else {
            const qreal x = t.left() + value * (t.width() - 1);
            painter.drawPolygon(QPolygonF{QPointF(x - 5, height()), QPointF(x, t.bottom() + 1), QPointF(x + 5, height())});
            painter.setPen(QPen(Qt::black, 3));
            painter.drawLine(QPointF(x, t.top() + 1), QPointF(x, t.bottom()));
            painter.setPen(QPen(Qt::white, 1));
            painter.drawLine(QPointF(x, t.top() + 1), QPointF(x, t.bottom()));
        }
    }
    void mousePressEvent(QMouseEvent *event) override { pick(event->position()); }
    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (event->buttons() & Qt::LeftButton)
            pick(event->position());
    }
    void wheelEvent(QWheelEvent *event) override
    {
        step(event->angleDelta().y() > 0 ? 1 : -1);
        event->accept();
    }
    void keyPressEvent(QKeyEvent *event) override
    {
        const bool up = event->key() == Qt::Key_Right || event->key() == Qt::Key_Up;
        const bool down = event->key() == Qt::Key_Left || event->key() == Qt::Key_Down;
        if (up || down)
            step(up ? 1 : -1);
        else
            QWidget::keyPressEvent(event);
    }

private:
    void pick(const QPointF &at)
    {
        const QRect t = track();
        const double value = m_orientation == Qt::Vertical ? 1 - (at.y() - t.top()) / std::max(1, t.height() - 1)
                                                           : (at.x() - t.left()) / std::max(1, t.width() - 1);
        m_picker->setChannelValue(m_channel, std::clamp(value, 0.0, 1.0));
    }
    void step(int direction)
    {
        const double unit = m_channel == int(Channel::Hue) ? 1.0 / 360 : m_channel >= int(Channel::Red) && m_channel <= int(Channel::Blue) ? 1.0 / 255 : 0.01;
        m_picker->setChannelValue(m_channel, std::clamp(m_picker->channelValue(m_channel) + direction * unit, 0.0, 1.0));
    }

    ColorPicker *m_picker;
    int m_channel;
    Qt::Orientation m_orientation;
};

// One color as a swatch (alpha over a checkerboard); clickable.
class ColorSwatch : public QWidget
{
public:
    ColorSwatch(const QString &name, QWidget *parent)
        : QWidget(parent)
    {
        setObjectName(name);
        setFixedSize(72, 26);
    }
    QColor color;
    std::function<void()> clicked;

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        const QRect box = rect().adjusted(0, 0, -1, -1);
        paintChecker(painter, box, 6);
        painter.fillRect(box, color);
        painter.setPen(frameColor(this));
        painter.drawRect(box);
    }
    void mousePressEvent(QMouseEvent *) override
    {
        if (clicked)
            clicked();
    }
};

// A row of swatches: the colors chosen last, or the colors of the document (with counts). A
// click takes one, a double click takes it and closes the dialog.
class SwatchRow : public QWidget
{
public:
    SwatchRow(const QString &name, int count, const QString &empty, QWidget *parent)
        : QWidget(parent)
        , m_empty(empty)
    {
        setObjectName(name);
        setMinimumSize(count * (kSwatch + 4), kSwatch + 2);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
    std::vector<QColor> colors;
    std::vector<int> counts; // empty: none shown
    std::function<void(const QColor &)> picked;
    std::function<void()> accepted;
    QSize sizeHint() const override { return minimumSize(); }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        if (colors.empty()) {
            painter.setPen(palette().color(QPalette::PlaceholderText));
            painter.drawText(rect(), Qt::AlignLeft | Qt::AlignVCenter, m_empty);
            return;
        }
        for (size_t i = 0; i < colors.size(); ++i) {
            const QRect box = boxOf(i);
            if (box.right() > width())
                break; // more than fit
            paintChecker(painter, box, 5);
            painter.fillRect(box, colors[i]);
            painter.setPen(frameColor(this));
            painter.drawRect(box.adjusted(0, 0, -1, -1));
        }
    }
    void mousePressEvent(QMouseEvent *event) override
    {
        for (size_t i = 0; i < colors.size(); ++i)
            if (boxOf(i).contains(event->position().toPoint()) && picked)
                picked(colors[i]);
    }
    void mouseDoubleClickEvent(QMouseEvent *event) override
    {
        mousePressEvent(event);
        if (accepted)
            accepted();
    }
    bool event(QEvent *event) override
    {
        if (event->type() == QEvent::ToolTip) {
            const QPoint at = static_cast<QHelpEvent *>(event)->pos();
            setToolTip(QString());
            for (size_t i = 0; i < colors.size(); ++i) {
                if (!boxOf(i).contains(at))
                    continue;
                const QString name = ColorButton::colorName(colors[i]);
                setToolTip(i < counts.size() ? ColorPicker::tr("%1: used %n time(s)", nullptr, counts[i]).arg(name) : name);
            }
        }
        return QWidget::event(event);
    }

private:
    QRect boxOf(size_t i) const { return QRect(int(i) * (kSwatch + 4), 1, kSwatch, kSwatch); }
    QString m_empty;
};

ColorPicker::ColorPicker(QWidget *parent)
    : QWidget(parent)
    , m_field(new ColorField(this))
    , m_bar(new ChannelSlider(this, int(Channel::Hue), Qt::Vertical))
    , m_new(new ColorSwatch(QStringLiteral("newColor"), this))
    , m_old(new ColorSwatch(QStringLiteral("originalColor"), this))
    , m_recent(new SwatchRow(QStringLiteral("recentColors"), int(kRecent), tr("No colors chosen yet"), this))
    , m_documentColors(new SwatchRow(QStringLiteral("documentColors"), int(kRecent), QString(), this))
    , m_hex(new QLineEdit(this))
{
    setObjectName(QStringLiteral("colorPicker"));
    m_bar->setObjectName(QStringLiteral("channelBar"));
    m_bar->setToolTip(tr("The channel chosen with the radio buttons"));

    // Right: the new and the original color, a row per channel, alpha, hex.
    auto *values = new QGridLayout;
    values->setHorizontalSpacing(8);
    values->setVerticalSpacing(4);
    values->setColumnStretch(1, 1);
    auto *compare = new QGridLayout;
    compare->setHorizontalSpacing(8);
    compare->addWidget(new QLabel(tr("New"), this), 0, 0);
    compare->addWidget(m_new, 0, 1);
    compare->addWidget(new QLabel(tr("Original"), this), 1, 0);
    compare->addWidget(m_old, 1, 1);
    compare->setColumnStretch(2, 1);
    m_old->setToolTip(tr("Click to go back to the original color"));
    m_old->clicked = [this] { setColor(m_original); };
    values->addLayout(compare, 0, 0, 1, 3);
    values->setRowMinimumHeight(1, 8);

    const struct
    {
        const char *label;
        const char *name;
        int max;
        const char *suffix;
    } rows[] = {{"H", "hue", 359, "°"}, {"S", "saturation", 100, " %"}, {"B", "brightness", 100, " %"},
                {"R", "red", 255, ""},  {"G", "green", 255, ""},        {"B", "blue", 255, ""},
                {"A", "alpha", 100, " %"}};
    int row = 2;
    for (int i = 0; i < 7; ++i) {
        if (i == 3 || i == 6)
            values->setRowMinimumHeight(row++, 6); // a gap between HSB, RGB and alpha
        m_sliders[i] = new ChannelSlider(this, i, Qt::Horizontal);
        m_sliders[i]->setObjectName(QStringLiteral("slider_") + QLatin1String(rows[i].name));
        m_spins[i] = new QSpinBox(this);
        m_spins[i]->setObjectName(QStringLiteral("value_") + QLatin1String(rows[i].name));
        m_spins[i]->setRange(0, rows[i].max);
        m_spins[i]->setSuffix(QString::fromUtf8(rows[i].suffix));
        m_spins[i]->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        if (i == 0)
            m_spins[i]->setWrapping(true);
        if (i < 6) {
            m_radios[i] = new QRadioButton(QString::fromUtf8(rows[i].label), this);
            m_radios[i]->setObjectName(QStringLiteral("channel_") + QLatin1String(rows[i].name));
            m_radios[i]->setToolTip(tr("The bar shows this channel, the field the other two"));
            values->addWidget(m_radios[i], row, 0);
            connect(m_radios[i], &QRadioButton::toggled, this, [this, i](bool on) {
                if (on)
                    setChannel(Channel(i));
            });
        } else {
            auto *label = new QLabel(QStringLiteral("A"), this);
            label->setToolTip(tr("Alpha: 0 % is transparent, 100 % opaque"));
            label->setIndent(22); // under the radio buttons' text
            values->addWidget(label, row, 0);
            m_alphaWidgets[0] = label;
        }
        values->addWidget(m_sliders[i], row, 1);
        values->addWidget(m_spins[i], row, 2);
        connect(m_spins[i], &QSpinBox::valueChanged, this, [this, i](int value) {
            if (m_updating)
                return;
            if (i < 3) {
                setHsv({double(m_spins[0]->value()), m_spins[1]->value() / 100.0, m_spins[2]->value() / 100.0}, m_alpha);
            } else if (i < 6) {
                setRgb(m_spins[3]->value(), m_spins[4]->value(), m_spins[5]->value(), m_alpha);
            } else {
                setHsv(m_hsv, value / 100.0);
            }
        });
        ++row;
    }
    m_alphaWidgets[1] = m_sliders[kAlpha];
    m_alphaWidgets[2] = m_spins[kAlpha];
    // Every number field as wide as the widest.
    int width = 0;
    for (QSpinBox *spin : m_spins)
        width = std::max(width, spin->sizeHint().width());
    for (QSpinBox *spin : m_spins)
        spin->setFixedWidth(width);

    values->setRowMinimumHeight(row++, 6);
    auto *hexLabel = new QLabel(QStringLiteral("#"), this);
    hexLabel->setIndent(22);
    values->addWidget(hexLabel, row, 0);
    m_hex->setObjectName(QStringLiteral("value_hex"));
    m_hex->setMaxLength(9);
    m_hex->setToolTip(tr("RRGGBB, or RRGGBBAA with alpha"));
    m_hex->setFixedWidth(width + 30);
    values->addWidget(m_hex, row, 1, 1, 2, Qt::AlignLeft);
    connect(m_hex, &QLineEdit::textEdited, this, [this](const QString &text) {
        QString digits = text.trimmed();
        if (digits.startsWith(QLatin1Char('#')))
            digits.remove(0, 1);
        bool ok = false;
        const uint value = digits.toUInt(&ok, 16);
        if (!ok)
            return;
        if (digits.size() == 3)
            setRgb(int((value >> 8) & 15) * 17, int((value >> 4) & 15) * 17, int(value & 15) * 17, m_alpha);
        else if (digits.size() == 6)
            setRgb(int(value >> 16) & 255, int(value >> 8) & 255, int(value) & 255, m_alpha);
        else if (digits.size() == 8)
            setRgb(int(value >> 24) & 255, int(value >> 16) & 255, int(value >> 8) & 255, (value & 255) / 255.0);
    });
    values->setRowStretch(row + 1, 1);

    auto *top = new QHBoxLayout;
    top->setSpacing(6);
    top->addWidget(m_field, 0, Qt::AlignTop);
    top->addWidget(m_bar, 0, Qt::AlignTop);
    top->addSpacing(10);
    top->addLayout(values, 1);

    // The palettes: the colors chosen last, the colors of the document (most used first).
    auto *palettes = new QGridLayout;
    palettes->setHorizontalSpacing(8);
    palettes->addWidget(new QLabel(tr("Recent:"), this), 0, 0);
    palettes->addWidget(m_recent, 0, 1);
    m_documentLabel = new QLabel(tr("In the document:"), this);
    m_documentLabel->setToolTip(tr("The colors of the document, most used first; #f00, rgb(255, 0, 0) and hsl(0, 100%, 50%) count as one"));
    palettes->addWidget(m_documentLabel, 1, 0);
    palettes->addWidget(m_documentColors, 1, 1);
    palettes->setColumnStretch(1, 1);
    m_documentLabel->hide();
    m_documentColors->hide();

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addLayout(top);
    layout->addSpacing(4);
    layout->addLayout(palettes);

    for (SwatchRow *row : {m_recent, m_documentColors}) {
        row->picked = [this](const QColor &color) { setColor(color); };
        row->accepted = [this] { emit accepted(); };
    }
    m_radios[0]->setChecked(true);
    setColor(Qt::white);
    setOriginal(Qt::white);
}

QColor ColorPicker::color() const
{
    QColor color = m_exact.isValid() ? m_exact : QColor::fromRgb(hsvToRgb(m_hsv.h, m_hsv.s, m_hsv.v));
    color.setAlphaF(float(m_alpha));
    return color;
}

double ColorPicker::channelValue(int channel) const
{
    switch (channel) {
    case int(Channel::Hue): return m_hsv.h / 360.0;
    case int(Channel::Saturation): return m_hsv.s;
    case int(Channel::Brightness): return m_hsv.v;
    case int(Channel::Red): return color().redF();
    case int(Channel::Green): return color().greenF();
    case int(Channel::Blue): return color().blueF();
    default: return m_alpha;
    }
}

QColor ColorPicker::colorWith(int channel, double value) const
{
    if (channel <= int(Channel::Brightness)) {
        Hsv hsv = m_hsv;
        if (channel == int(Channel::Hue))
            hsv.h = value * 360;
        else if (channel == int(Channel::Saturation))
            hsv.s = value;
        else
            hsv.v = value;
        QColor c = QColor::fromRgb(hsvToRgb(hsv.h, hsv.s, hsv.v));
        c.setAlphaF(float(m_alpha));
        return c;
    }
    QColor c = color();
    const int v = int(std::lround(value * 255));
    if (channel == int(Channel::Red))
        c.setRed(v);
    else if (channel == int(Channel::Green))
        c.setGreen(v);
    else if (channel == int(Channel::Blue))
        c.setBlue(v);
    else
        c.setAlphaF(float(value));
    return c;
}

void ColorPicker::setChannelValue(int channel, double value)
{
    value = std::clamp(value, 0.0, 1.0);
    if (channel <= int(Channel::Brightness)) {
        Hsv hsv = m_hsv;
        if (channel == int(Channel::Hue))
            hsv.h = std::min(359.999, value * 360);
        else if (channel == int(Channel::Saturation))
            hsv.s = value;
        else
            hsv.v = value;
        setHsv(hsv, m_alpha);
    } else if (channel == kAlpha) {
        setHsv(m_hsv, value);
    } else {
        const QColor c = colorWith(channel, value);
        setRgb(c.red(), c.green(), c.blue(), m_alpha);
    }
}

void ColorPicker::setColor(const QColor &color)
{
    if (!color.isValid())
        return;
    setRgb(color.red(), color.green(), color.blue(), color.alphaF());
}

void ColorPicker::setOriginal(const QColor &color)
{
    m_original = color;
    m_old->color = color;
    m_old->update();
}

void ColorPicker::setChannel(Channel channel)
{
    m_channel = channel;
    {
        const QSignalBlocker blocker(m_radios[int(channel)]);
        m_radios[int(channel)]->setChecked(true);
    }
    m_bar->setChannel(int(channel));
    m_field->invalidate();
}

void ColorPicker::setAlphaShown(bool shown)
{
    m_alphaShown = shown;
    for (QWidget *widget : m_alphaWidgets)
        widget->setVisible(shown);
    if (!shown && m_alpha < 1)
        setHsv(m_hsv, 1);
}

void ColorPicker::setDocumentColors(const CountedColors &colors)
{
    m_documentColors->colors.clear();
    m_documentColors->counts.clear();
    for (const auto &[color, count] : colors) {
        m_documentColors->colors.push_back(color);
        m_documentColors->counts.push_back(count);
    }
    m_documentLabel->setVisible(!colors.empty());
    m_documentColors->setVisible(!colors.empty());
    m_documentColors->update();
}

void ColorPicker::setRecent(const std::vector<QColor> &colors)
{
    m_recent->colors.assign(colors.begin(), colors.begin() + qsizetype(std::min(colors.size(), kRecent)));
    m_recent->update();
}

void ColorPicker::setHsv(const Hsv &hsv, double alpha)
{
    if (hsv.h != m_hsv.h || hsv.s != m_hsv.s || hsv.v != m_hsv.v)
        m_exact = QColor(); // from now on the HSB values count
    m_hsv = hsv;
    m_alpha = m_alphaShown ? std::clamp(alpha, 0.0, 1.0) : 1.0;
    updateFields();
}

void ColorPicker::setRgb(int r, int g, int b, double alpha)
{
    const QColor hsv = QColor(r, g, b).toHsv();
    // A grey has no hue and black no saturation: keep the ones before (the field does not jump).
    m_hsv = {hsv.hsvHueF() < 0 ? m_hsv.h : hsv.hsvHueF() * 360.0, hsv.valueF() == 0 ? m_hsv.s : hsv.hsvSaturationF(), hsv.valueF()};
    m_exact = QColor(r, g, b); // keep the exact RGB: the HSB of the field rounds
    m_alpha = m_alphaShown ? std::clamp(alpha, 0.0, 1.0) : 1.0;
    updateFields();
}

void ColorPicker::updateFields()
{
    m_updating = true;
    const QColor rgb = color();
    m_spins[0]->setValue(int(std::lround(m_hsv.h)) % 360);
    m_spins[1]->setValue(int(std::lround(m_hsv.s * 100)));
    m_spins[2]->setValue(int(std::lround(m_hsv.v * 100)));
    m_spins[3]->setValue(rgb.red());
    m_spins[4]->setValue(rgb.green());
    m_spins[5]->setValue(rgb.blue());
    m_spins[kAlpha]->setValue(int(std::lround(m_alpha * 100)));
    if (!m_hex->hasFocus()) {
        QString hex = rgb.name(QColor::HexRgb).mid(1).toUpper();
        if (m_alpha < 1)
            hex += QStringLiteral("%1").arg(rgb.alpha(), 2, 16, QLatin1Char('0')).toUpper();
        m_hex->setText(hex);
    }
    m_updating = false;
    m_field->invalidate();
    m_bar->update();
    for (ChannelSlider *slider : m_sliders)
        slider->update();
    m_new->color = rgb;
    m_new->update();
    emit colorChanged(rgb);
}

QString ColorPicker::channelKey(Channel channel)
{
    static const char *keys[] = {"h", "s", "v", "r", "g", "b"};
    return QLatin1String(keys[int(channel)]);
}

ColorPicker::Channel ColorPicker::channelFromKey(const QString &key)
{
    for (int i = 0; i < 6; ++i)
        if (channelKey(Channel(i)) == key)
            return Channel(i);
    return Channel::Hue;
}

// ---------------------------------------------------------------- dialog

namespace {

ColorDialog::Defaults &storedDefaults()
{
    static ColorDialog::Defaults defaults;
    return defaults;
}

std::function<void(const ColorDialog::Defaults &)> &changedHandler()
{
    static std::function<void(const ColorDialog::Defaults &)> handler;
    return handler;
}

} // namespace

ColorDialog::Defaults ColorDialog::defaults()
{
    return storedDefaults();
}

void ColorDialog::setDefaults(const Defaults &defaults)
{
    storedDefaults() = defaults;
}

void ColorDialog::setDefaultsChanged(std::function<void(const Defaults &)> handler)
{
    changedHandler() = std::move(handler);
}

ColorDialog::ColorDialog(const QColor &initial, bool allowAlpha, QWidget *parent)
    : QDialog(parent)
    , m_picker(new ColorPicker(this))
    , m_allowAlpha(allowAlpha)
{
    setObjectName(QStringLiteral("colorDialog"));
    setWindowTitle(tr("Choose a Color"));
    const Defaults defaults = storedDefaults();
    m_picker->setAlphaShown(allowAlpha && defaults.alpha);
    m_picker->setChannel(defaults.channel);
    m_picker->setRecent(defaults.recent);
    m_picker->setColor(initial.isValid() ? initial : QColor(Qt::white));
    m_picker->setOriginal(initial.isValid() ? initial : QColor(Qt::white));
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(m_picker);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_picker, &ColorPicker::accepted, this, &QDialog::accept);
    layout->addWidget(buttons);
    // Always the same size (the user's wish: also with the document's colors; a free width grew
    // to over 1000 pixels on a Wayland desktop). The palettes show as many colors as fit.
    setFixedSize(sizeHint());
}

void ColorDialog::done(int result)
{
    // Remember the channel always, and the color when it was chosen.
    Defaults defaults = storedDefaults();
    defaults.channel = m_picker->channel();
    if (result == Accepted) {
        const QColor chosen = m_picker->color();
        std::erase(defaults.recent, chosen);
        defaults.recent.insert(defaults.recent.begin(), chosen);
        if (defaults.recent.size() > kRecent)
            defaults.recent.resize(kRecent);
    }
    storedDefaults() = defaults;
    if (changedHandler())
        changedHandler()(defaults);
    QDialog::done(result);
}

std::optional<QColor> ColorDialog::getColor(const QColor &initial, QWidget *parent, const QString &title, bool allowAlpha,
                                            const ColorPicker::CountedColors &documentColors)
{
    ColorDialog dialog(initial, allowAlpha, parent);
    if (!documentColors.empty()) {
        dialog.picker()->setDocumentColors(documentColors);
        dialog.setFixedSize(dialog.width(), dialog.sizeHint().height()); // one row more, the same width
    }
    if (!title.isEmpty())
        dialog.setWindowTitle(title);
    if (dialog.exec() != Accepted)
        return std::nullopt;
    return dialog.picker()->color();
}

// ---------------------------------------------------------------- button

ColorButton::ColorButton(const QColor &color, bool allowAlpha, QWidget *parent)
    : QToolButton(parent)
    , m_allowAlpha(allowAlpha)
{
    setObjectName(QStringLiteral("colorButton"));
    setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    setColor(color);
    connect(this, &QToolButton::clicked, this, [this] {
        if (const auto chosen = ColorDialog::getColor(m_color, this, {}, m_allowAlpha))
            setColor(*chosen);
    });
}

QString ColorButton::colorName(const QColor &color)
{
    return (color.alpha() == 255 ? color.name(QColor::HexRgb) : color.name(QColor::HexArgb)).toUpper();
}

void ColorButton::setColor(const QColor &color)
{
    if (!color.isValid())
        return;
    const bool changed = color != m_color;
    m_color = color;
    QPixmap swatch(28, 14);
    swatch.fill(Qt::transparent);
    QPainter painter(&swatch);
    paintChecker(painter, swatch.rect());
    painter.fillRect(swatch.rect(), color);
    painter.setPen(QColor(128, 128, 128));
    painter.drawRect(swatch.rect().adjusted(0, 0, -1, -1));
    painter.end();
    setIcon(QIcon(swatch));
    setIconSize(swatch.size());
    setText(colorName(color));
    if (changed)
        emit colorChanged(color);
}

} // namespace wplus
