#include "HistogramPanel.h"

#include "core/Document.h"
#include "editor/EditorView.h"

#include <QApplication>
#include <QCheckBox>
#include <QElapsedTimer>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QThreadPool>
#include <QToolTip>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <cmath>

namespace wplus {

namespace {

enum Column { ByteColumn, DecimalColumn, CharColumn, CountColumn, PercentColumn };
constexpr int kSortRole = Qt::UserRole;

QString byteText(int byte)
{
    return QStringLiteral("0x") + QString::number(byte, 16).toUpper().rightJustified(2, QLatin1Char('0'));
}

QString charText(int byte)
{
    static const char *const names[33] = {"NUL", "SOH", "STX", "ETX", "EOT", "ENQ", "ACK", "BEL", "BS", "TAB", "LF",
                                          "VT",  "FF",  "CR",  "SO",  "SI",  "DLE", "DC1", "DC2", "DC3", "DC4", "NAK",
                                          "SYN", "ETB", "CAN", "EM",  "SUB", "ESC", "FS",  "GS",  "RS",  "US",  "SPACE"};
    if (byte <= 0x20)
        return QLatin1String(names[byte]);
    if (byte == 0x7F)
        return QStringLiteral("DEL");
    return byte < 0x7F ? QString(QChar(byte)) : QString();
}

// Sorts by the number behind the text.
class Row : public QTreeWidgetItem
{
public:
    using QTreeWidgetItem::QTreeWidgetItem;
    bool operator<(const QTreeWidgetItem &other) const override
    {
        const int column = treeWidget() ? treeWidget()->sortColumn() : 0;
        const QVariant a = data(column, kSortRole);
        const QVariant b = other.data(column, kSortRole);
        if (a.isValid() && b.isValid())
            return a.toDouble() < b.toDouble();
        return QTreeWidgetItem::operator<(other);
    }
};

} // namespace

// The 256 counts as bars, byte value from left to right; hover names the value, a click picks
// it, a double-click goes to its next occurrence.
class HistogramChart : public QWidget
{
    Q_OBJECT

public:
    explicit HistogramChart(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setObjectName(QStringLiteral("histogramChart"));
        setMinimumHeight(120);
        setMouseTracking(true);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    }

    void setHistogram(const ByteHistogram *histogram, bool logarithmic)
    {
        m_histogram = histogram;
        m_logarithmic = logarithmic;
        update();
    }
    void setCurrent(int byte)
    {
        m_current = byte;
        update();
    }
    int byteAt(int x) const
    {
        const QRectF area = plotArea();
        if (x < area.left() || x >= area.right())
            return -1;
        return std::clamp(int((x - area.left()) * 256 / area.width()), 0, 255);
    }
    QSize sizeHint() const override { return {300, 160}; }

signals:
    void picked(int byte);
    void activated(int byte);

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        const QPalette pal = palette();
        painter.fillRect(rect(), pal.color(QPalette::Base));
        const QRectF area = plotArea();
        painter.setPen(pal.color(QPalette::Mid));
        painter.drawLine(area.bottomLeft(), area.bottomRight());
        // The ASCII range 0x20-0x7E, faintly.
        const qreal step = area.width() / 256;
        QColor ascii = pal.color(QPalette::Highlight);
        ascii.setAlpha(18);
        painter.fillRect(QRectF(area.left() + 0x20 * step, area.top(), 0x5F * step, area.height()), ascii);
        painter.setPen(pal.color(QPalette::PlaceholderText));
        const QFontMetrics fm = fontMetrics();
        for (const int mark : {0x00, 0x40, 0x80, 0xC0, 0xFF})
            painter.drawText(QPointF(std::min(area.left() + mark * step, area.right() - fm.horizontalAdvance(QStringLiteral("FF"))),
                                     area.bottom() + fm.ascent() + 2),
                             QString::number(mark, 16).toUpper().rightJustified(2, QLatin1Char('0')));
        if (!m_histogram || m_histogram->total <= 0)
            return;
        qint64 most = 1;
        for (const qint64 c : m_histogram->counts)
            most = std::max(most, c);
        const auto height = [&](qint64 c) {
            if (c <= 0)
                return 0.0;
            const double share = m_logarithmic ? std::log1p(double(c)) / std::log1p(double(most)) : double(c) / double(most);
            return std::max(1.0, share * area.height());
        };
        const QColor bar = pal.color(QPalette::Highlight);
        for (int b = 0; b < 256; ++b) {
            const double h = height(m_histogram->counts[size_t(b)]);
            if (h <= 0)
                continue;
            // At least two pixels wide, so a single rare value is seen in a narrow dock.
            const QRectF r(area.left() + b * step, area.bottom() - h, std::max<qreal>(2, step - (step > 3 ? 1 : 0)), h);
            painter.fillRect(r, b == m_current ? pal.color(QPalette::Link) : bar);
        }
    }
    void mouseMoveEvent(QMouseEvent *event) override
    {
        const int byte = byteAt(int(event->position().x()));
        if (byte < 0 || !m_histogram || m_histogram->total <= 0) {
            QToolTip::hideText();
            return;
        }
        const qint64 count = m_histogram->counts[size_t(byte)];
        QToolTip::showText(event->globalPosition().toPoint(),
                           tr("%1 %2: %L3 (%4%)")
                               .arg(byteText(byte), charText(byte))
                               .arg(count)
                               .arg(QLocale().toString(100.0 * double(count) / double(m_histogram->total), 'f', 3)),
                           this);
    }
    void mousePressEvent(QMouseEvent *event) override
    {
        if (const int byte = byteAt(int(event->position().x())); byte >= 0)
            emit picked(byte);
    }
    void mouseDoubleClickEvent(QMouseEvent *event) override
    {
        if (const int byte = byteAt(int(event->position().x())); byte >= 0)
            emit activated(byte);
    }

private:
    QRectF plotArea() const
    {
        const int labels = fontMetrics().height() + 4;
        return QRectF(6, 6, width() - 12, height() - 12 - labels);
    }

    const ByteHistogram *m_histogram = nullptr;
    bool m_logarithmic = false;
    int m_current = -1;
};

HistogramPanel::HistogramPanel(QWidget *parent)
    : QWidget(parent)
    , m_selectionOnly(new QCheckBox(tr("Only the &selection"), this))
    , m_logarithmic(new QCheckBox(tr("&Logarithmic"), this))
    , m_hideZero(new QCheckBox(tr("&Hide values that do not occur"), this))
    , m_refresh(new QPushButton(tr("&Refresh"), this))
    , m_summary(new QLabel(this))
    , m_chart(new HistogramChart(this))
    , m_table(new QTreeWidget(this))
{
    setObjectName(QStringLiteral("histogramPanel"));
    m_selectionOnly->setObjectName(QStringLiteral("histogramSelection"));
    m_logarithmic->setObjectName(QStringLiteral("histogramLogarithmic"));
    m_logarithmic->setToolTip(tr("Rare values stay visible next to very common ones"));
    m_logarithmic->setChecked(true);
    m_hideZero->setObjectName(QStringLiteral("histogramHideZero"));
    m_refresh->setObjectName(QStringLiteral("histogramRefresh"));
    m_summary->setObjectName(QStringLiteral("histogramSummary"));
    m_summary->setWordWrap(true);
    connect(m_selectionOnly, &QCheckBox::toggled, this, &HistogramPanel::refresh);
    connect(m_refresh, &QPushButton::clicked, this, &HistogramPanel::refresh);
    connect(m_logarithmic, &QCheckBox::toggled, this, [this](bool on) { m_chart->setHistogram(&m_histogram, on); });
    connect(m_hideZero, &QCheckBox::toggled, this, &HistogramPanel::fillTable);

    m_table->setObjectName(QStringLiteral("histogramTable"));
    m_table->setRootIsDecorated(false);
    m_table->setUniformRowHeights(true);
    m_table->setHeaderLabels({tr("Byte"), tr("Decimal"), tr("Character"), tr("Count"), tr("Percent")});
    m_table->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_table->setSortingEnabled(true);
    m_table->sortByColumn(CountColumn, Qt::DescendingOrder);
    m_table->setToolTip(tr("Double-click: select the next occurrence"));
    const QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    for (int b = 0; b < 256; ++b) {
        auto *row = new Row(m_table);
        row->setText(ByteColumn, byteText(b));
        row->setData(ByteColumn, kSortRole, b);
        row->setFont(ByteColumn, fixed);
        row->setText(DecimalColumn, QString::number(b));
        row->setData(DecimalColumn, kSortRole, b);
        row->setText(CharColumn, charText(b));
        row->setTextAlignment(CountColumn, Qt::AlignRight | Qt::AlignVCenter);
        row->setTextAlignment(PercentColumn, Qt::AlignRight | Qt::AlignVCenter);
        row->setData(0, Qt::UserRole + 1, b);
    }
    const auto byteOf = [](QTreeWidgetItem *item) { return item ? item->data(0, Qt::UserRole + 1).toInt() : -1; };
    connect(m_table, &QTreeWidget::currentItemChanged, this, [this, byteOf](QTreeWidgetItem *item) { m_chart->setCurrent(byteOf(item)); });
    connect(m_table, &QTreeWidget::itemActivated, this, [this, byteOf](QTreeWidgetItem *item) { findNext(byteOf(item)); });
    connect(m_chart, &HistogramChart::picked, this, [this, byteOf](int byte) {
        for (int i = 0; i < m_table->topLevelItemCount(); ++i) {
            if (byteOf(m_table->topLevelItem(i)) == byte) {
                m_table->setCurrentItem(m_table->topLevelItem(i));
                m_table->scrollToItem(m_table->topLevelItem(i));
            }
        }
    });
    connect(m_chart, &HistogramChart::activated, this, &HistogramPanel::findNext);

    auto *options = new QHBoxLayout;
    options->addWidget(m_selectionOnly);
    options->addWidget(m_logarithmic);
    options->addStretch();
    options->addWidget(m_refresh);
    auto *layout = new QVBoxLayout(this);
    layout->addLayout(options);
    layout->addWidget(m_summary);
    layout->addWidget(m_chart);
    layout->addWidget(m_hideZero);
    layout->addWidget(m_table, 1);
    display(ByteHistogram());
}

HistogramPanel::~HistogramPanel()
{
    cancel();
}

void HistogramPanel::cancel()
{
    if (m_cancel)
        *m_cancel = true;
    m_cancel.reset();
    ++m_generation;
    m_counting = false;
}

void HistogramPanel::setView(EditorView *view)
{
    if (view == m_view)
        return;
    m_view = view;
    refresh();
}

void HistogramPanel::refresh()
{
    cancel();
    if (!m_view) {
        display(ByteHistogram());
        m_summary->clear();
        return;
    }
    const Document *document = m_view->document();
    qint64 from = 0;
    qint64 to = document->size();
    if (m_selectionOnly->isChecked() && m_view->hasSelection()) {
        from = m_view->selectionStart();
        to = m_view->selectionEnd();
    }
    m_counting = true;
    m_summary->setText(tr("Counting..."));
    m_cancel = std::make_shared<std::atomic_bool>(false);
    const quint64 generation = m_generation;
    QPointer<HistogramPanel> self(this);
    QThreadPool::globalInstance()->start([self, generation, cancel = m_cancel, text = document->snapshot(), from, to] {
        QElapsedTimer sinceReport;
        sinceReport.start();
        const auto progress = [&](qint64 done) {
            if (sinceReport.elapsed() < 300)
                return;
            sinceReport.restart();
            const int percent = int(100 * done / std::max<qint64>(1, to - from));
            QMetaObject::invokeMethod(qApp, [self, generation, percent] {
                if (self && self->m_generation == generation)
                    self->m_summary->setText(tr("Counting... %1%").arg(percent));
            });
        };
        auto histogram = std::make_shared<ByteHistogram>(byteHistogram(text, from, to, cancel.get(), progress));
        QMetaObject::invokeMethod(qApp, [self, generation, histogram] {
            if (!self || self->m_generation != generation || histogram->cancelled)
                return;
            self->m_counting = false;
            self->m_cancel.reset();
            self->display(*histogram);
            emit self->finished();
        });
    });
}

void HistogramPanel::display(const ByteHistogram &histogram)
{
    m_histogram = histogram;
    m_chart->setHistogram(&m_histogram, m_logarithmic->isChecked());
    fillTable();
    if (histogram.total <= 0) {
        m_summary->setText(m_view ? tr("No bytes.") : QString());
        return;
    }
    const auto most = std::max_element(histogram.counts.begin(), histogram.counts.end());
    const int common = int(most - histogram.counts.begin());
    m_summary->setText(tr("%L1 bytes, %2 different values, entropy %3 bits per byte; most frequent: %4 (%5%)")
                           .arg(histogram.total)
                           .arg(histogram.distinct())
                           .arg(QLocale().toString(histogram.entropy(), 'f', 3))
                           .arg(byteText(common))
                           .arg(QLocale().toString(100.0 * double(*most) / double(histogram.total), 'f', 2)));
}

void HistogramPanel::fillTable()
{
    m_table->setSortingEnabled(false);
    const double total = double(std::max<qint64>(1, m_histogram.total));
    for (int i = 0; i < m_table->topLevelItemCount(); ++i) {
        QTreeWidgetItem *row = m_table->topLevelItem(i);
        const int b = row->data(0, Qt::UserRole + 1).toInt();
        const qint64 count = m_histogram.counts[size_t(b)];
        row->setText(CountColumn, QLocale().toString(count));
        row->setData(CountColumn, kSortRole, double(count));
        row->setText(PercentColumn, QLocale().toString(100.0 * double(count) / total, 'f', 3));
        row->setData(PercentColumn, kSortRole, double(count));
        row->setHidden(m_hideZero->isChecked() && count == 0);
    }
    m_table->setSortingEnabled(true);
}

void HistogramPanel::findNext(int byte)
{
    if (!m_view || byte < 0 || byte > 255)
        return;
    const Document *document = m_view->document();
    const qint64 after = m_view->hasSelection() ? m_view->selectionStart() + 1 : m_view->caretPosition();
    QPointer<HistogramPanel> self(this);
    QPointer<EditorView> view(m_view);
    QThreadPool::globalInstance()->start([self, view, text = document->snapshot(), byte, after] {
        qint64 found = findByte(text, quint8(byte), after, text.size());
        if (found < 0)
            found = findByte(text, quint8(byte), 0, after);
        QMetaObject::invokeMethod(qApp, [self, view, found, byte] {
            if (!self || self->m_view != view)
                return;
            if (found < 0)
                self->m_summary->setText(tr("%1 does not occur.").arg(byteText(byte)));
            else
                emit self->jumpRequested(found, 1);
        });
    });
}

} // namespace wplus

#include "HistogramPanel.moc"
