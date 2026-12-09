#include "CompletionPopup.h"

#include <QApplication>
#include <QLinearGradient>
#include <QListWidget>
#include <QPainter>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QVBoxLayout>

namespace wplus {

namespace {

constexpr int kDetailRole = Qt::UserRole + 1;
constexpr int kVisibleRows = 10;
constexpr int kMaxWidth = 520;
constexpr int kTextMargin = 4;      // QStyledItemDelegate's text margin on each side (about)
constexpr int kDetailGap = 24;      // between the label and the detail
constexpr int kMinDetailRoom = 60;  // less: no detail in the row
constexpr int kFade = 14;           // the soft edges of a running detail
constexpr int kPixelsPerSecond = 45;
constexpr int kPauseMs = 1200;      // at the start and at the end before it runs again
constexpr int kFrameMs = 33;

// The label on the left, always whole; the detail (e.g. "in 3 of 3 entries", a schema's
// description) greyed on the right in the room left. A detail that does not fit is shortened
// with "…"; in the current row it runs from right to left instead (`scroll` pixels).
class ItemDelegate : public QStyledItemDelegate
{
public:
    ItemDelegate(const int *scroll, QObject *parent) : QStyledItemDelegate(parent), m_scroll(scroll) {}

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QStyleOptionViewItem item = option;
        initStyleOption(&item, index);
        const QString detail = index.data(kDetailRole).toString();
        QStyledItemDelegate::paint(painter, item, index);
        if (detail.isEmpty())
            return;
        const int room = CompletionPopup::detailRoom(item.fontMetrics, item.rect.width(), item.text);
        if (room <= 0)
            return;
        const bool selected = item.state & QStyle::State_Selected;
        painter->save();
        QColor color = item.palette.color(selected ? QPalette::HighlightedText : QPalette::Text);
        color.setAlpha(150);
        painter->setPen(color);
        const QRect area = item.rect.adjusted(kTextMargin, 0, -6, 0);
        const int full = item.fontMetrics.horizontalAdvance(detail);
        if (full <= room) {
            painter->drawText(area, Qt::AlignVCenter | Qt::AlignRight, detail);
        } else if (!selected) {
            painter->drawText(area, Qt::AlignVCenter | Qt::AlignRight, item.fontMetrics.elidedText(detail, Qt::ElideRight, room));
        } else {
            // The current row: the whole text runs through the room, its edges fade out.
            const QRect window(area.right() + 1 - room, area.top(), room, area.height());
            painter->setClipRect(window);
            painter->drawText(QRect(window.left() - *m_scroll, window.top(), full + 2, window.height()),
                              Qt::AlignVCenter | Qt::AlignLeft, detail);
            const QColor back = item.palette.color(QPalette::Highlight);
            QColor clear = back;
            clear.setAlpha(0);
            const auto fade = [&](int x, bool fromLeft) {
                QLinearGradient gradient(x, 0, x + kFade, 0);
                gradient.setColorAt(0, fromLeft ? back : clear);
                gradient.setColorAt(1, fromLeft ? clear : back);
                painter->fillRect(QRect(x, window.top(), kFade, window.height()), gradient);
            };
            if (*m_scroll > 0)
                fade(window.left(), true);
            if (*m_scroll < full - room)
                fade(window.right() + 1 - kFade, false);
        }
        painter->restore();
    }

private:
    const int *m_scroll;
};

} // namespace

CompletionPopup::CompletionPopup(QWidget *editor)
    : QFrame(editor, Qt::ToolTip | Qt::FramelessWindowHint) // a tool tip window never takes the focus
    , m_list(new QListWidget(this))
    , m_timer(new QTimer(this))
{
    setAttribute(Qt::WA_ShowWithoutActivating);
    setFrameShape(QFrame::StyledPanel);
    setFocusPolicy(Qt::NoFocus);
    m_list->setFocusPolicy(Qt::NoFocus);
    m_list->setFrameShape(QFrame::NoFrame);
    m_list->setItemDelegate(new ItemDelegate(&m_scroll, m_list));
    m_list->setUniformItemSizes(true);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(1, 1, 1, 1);
    layout->addWidget(m_list);
    connect(m_list, &QListWidget::itemDoubleClicked, this,
            [this](QListWidgetItem *item) { emit activated(m_list->row(item)); });
    connect(m_list, &QListWidget::currentRowChanged, this, [this] { restartScrolling(); });
    m_timer->setInterval(kFrameMs);
    connect(m_timer, &QTimer::timeout, this, [this] { advanceScrolling(m_clock.elapsed()); });
}

int CompletionPopup::detailRoom(const QFontMetrics &metrics, int rowWidth, const QString &label)
{
    const int room = rowWidth - 2 * kTextMargin - 6 - metrics.horizontalAdvance(label) - kDetailGap;
    return room >= kMinDetailRoom ? room : 0;
}

int CompletionPopup::rowWidth() const
{
    // The rows' width as the list lays them out (the popup's inside, less a scroll bar).
    const int scrollBar = m_list->count() > kVisibleRows ? m_list->style()->pixelMetric(QStyle::PM_ScrollBarExtent) : 0;
    return width() - 2 - scrollBar;
}

void CompletionPopup::restartScrolling()
{
    m_scroll = 0;
    m_overflow = 0;
    if (const QListWidgetItem *item = m_list->currentItem()) {
        const QString detail = item->data(kDetailRole).toString();
        const QFontMetrics metrics = m_list->fontMetrics();
        const int room = detailRoom(metrics, rowWidth(), item->text());
        if (room > 0 && !detail.isEmpty())
            m_overflow = std::max(0, metrics.horizontalAdvance(detail) - room);
    }
    m_clock.start();
    if (m_overflow > 0 && isVisible())
        m_timer->start();
    else
        m_timer->stop();
    m_list->viewport()->update();
}

void CompletionPopup::advanceScrolling(qint64 elapsedMs)
{
    if (m_overflow <= 0)
        return;
    // Wait, run to the end, wait, back to the start.
    const qint64 runMs = qint64(m_overflow) * 1000 / kPixelsPerSecond;
    const qint64 t = elapsedMs % (kPauseMs + runMs + kPauseMs);
    const int scroll = t < kPauseMs ? 0 : t < kPauseMs + runMs ? int((t - kPauseMs) * kPixelsPerSecond / 1000) : m_overflow;
    if (scroll == m_scroll)
        return;
    m_scroll = scroll;
    if (const QListWidgetItem *item = m_list->currentItem())
        m_list->viewport()->update(m_list->visualItemRect(item));
}

bool CompletionPopup::currentDetailScrolls() const
{
    return m_overflow > 0;
}

void CompletionPopup::showEvent(QShowEvent *event)
{
    QFrame::showEvent(event);
    restartScrolling();
}

void CompletionPopup::hideEvent(QHideEvent *event)
{
    m_timer->stop(); // no work while nothing is shown
    QFrame::hideEvent(event);
}

void CompletionPopup::setItems(const std::vector<CompletionItem> &items)
{
    m_list->clear();
    int widest = 120;
    const QFontMetrics metrics = m_list->fontMetrics();
    for (const CompletionItem &completion : items) {
        auto *item = new QListWidgetItem(completion.label, m_list);
        item->setData(kDetailRole, completion.detail);
        widest = std::max(widest, metrics.horizontalAdvance(completion.label) + kDetailGap + metrics.horizontalAdvance(completion.detail));
    }
    const int rowHeight = std::max(metrics.height() + 4, m_list->sizeHintForRow(0));
    resize(std::min(widest + 30, kMaxWidth), rowHeight * std::min<int>(int(items.size()), kVisibleRows) + 4);
    if (!items.empty())
        m_list->setCurrentRow(0);
    restartScrolling();
}

int CompletionPopup::count() const
{
    return m_list->count();
}

int CompletionPopup::currentIndex() const
{
    return m_list->currentRow();
}

void CompletionPopup::moveSelection(int delta)
{
    if (m_list->count() == 0)
        return;
    const int count = m_list->count();
    m_list->setCurrentRow(((m_list->currentRow() + delta) % count + count) % count);
}

QString CompletionPopup::label(int index) const
{
    const QListWidgetItem *item = m_list->item(index);
    return item ? item->text() : QString();
}

QString CompletionPopup::detail(int index) const
{
    const QListWidgetItem *item = m_list->item(index);
    return item ? item->data(kDetailRole).toString() : QString();
}

} // namespace wplus
