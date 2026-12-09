#include "DocumentTabs.h"

#include "core/NaturalCompare.h"

#include <QApplication>
#include <QCollator>
#include <QContextMenuEvent>
#include <QFileInfo>
#include <QHelpEvent>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QTabBar>
#include <QToolButton>
#include <QDir>
#include <QToolTip>

#include <algorithm>

namespace wplus {

namespace {

// Sizes of a tab, in pixels.
constexpr int kPadLeft = 10;
constexpr int kIconWidth = 11;
constexpr int kIconHeight = 14;
constexpr int kIconGap = 7;
constexpr int kTextGap = 8;
constexpr int kButton = 16;
constexpr int kPadRight = 6;
constexpr int kStatusLine = 3;

QColor mix(const QColor &a, const QColor &b, qreal t)
{
    return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * t, a.greenF() + (b.greenF() - a.greenF()) * t,
                            a.blueF() + (b.blueF() - a.blueF()) * t);
}

} // namespace

// ---------------------------------------------------------------- DocumentTabs

DocumentTabs::DocumentTabs(QWidget *parent)
    : QTabWidget(parent)
{
    setDocumentMode(true);
    tabBar()->hide(); // DocumentTabBar draws the tabs
    m_bar = new DocumentTabBar(this);
    connect(m_bar, &DocumentTabBar::closeRequested, this, &QTabWidget::tabCloseRequested);
    connect(this, &QTabWidget::currentChanged, this, [this](int index) {
        if (index >= 0) {
            DocumentTabInfo tab = info(index);
            tab.lastUsed = ++m_serial;
            tabBar()->setTabData(index, QVariant::fromValue(tab));
        }
        m_bar->update();
        m_bar->ensureVisible(index);
    });
}

DocumentTabInfo DocumentTabs::info(int index) const
{
    return tabBar()->tabData(index).value<DocumentTabInfo>();
}

void DocumentTabs::setInfo(int index, const DocumentTabInfo &info)
{
    if (index < 0 || index >= count())
        return;
    tabBar()->setTabData(index, QVariant::fromValue(info));
    changed();
}

void DocumentTabs::setTitle(int index, const QString &title, const QString &path)
{
    if (index < 0 || index >= count())
        return;
    DocumentTabInfo tab = info(index);
    if (tabText(index) == title && tab.path == path)
        return;
    tab.path = path;
    tabBar()->setTabData(index, QVariant::fromValue(tab));
    setTabText(index, title);
    setTabToolTip(index, path);
    changed();
}

void DocumentTabs::setModified(int index, bool on)
{
    DocumentTabInfo tab = info(index);
    if (tab.modified != on) {
        tab.modified = on;
        setInfo(index, tab);
    }
}

void DocumentTabs::setReadOnly(int index, bool on)
{
    DocumentTabInfo tab = info(index);
    if (tab.readOnly != on) {
        tab.readOnly = on;
        setInfo(index, tab);
    }
}

void DocumentTabs::setChangedOutside(int index, bool on)
{
    DocumentTabInfo tab = info(index);
    if (tab.changedOutside != on) {
        tab.changedOutside = on;
        setInfo(index, tab);
    }
}

int DocumentTabs::pinnedCount() const
{
    int pinned = 0;
    while (pinned < count() && isPinned(pinned))
        ++pinned;
    return pinned;
}

int DocumentTabs::setPinned(int index, bool on)
{
    if (index < 0 || index >= count() || isPinned(index) == on)
        return index;
    const int pinned = pinnedCount();
    DocumentTabInfo tab = info(index);
    tab.pinned = on;
    tabBar()->setTabData(index, QVariant::fromValue(tab));
    // Pinned: after the other pinned tabs. Unpinned: the first of the others.
    const int target = on ? pinned : pinned - 1;
    if (target != index)
        tabBar()->moveTab(index, target);
    changed();
    m_bar->ensureVisible(currentIndex());
    return target;
}

void DocumentTabs::moveTab(int from, int to)
{
    if (from < 0 || from >= count() || to < 0 || to >= count() || from == to)
        return;
    const int pinned = pinnedCount();
    to = isPinned(from) ? std::min(to, pinned - 1) : std::max(to, pinned);
    if (to == from)
        return;
    tabBar()->moveTab(from, to);
    changed();
}

void DocumentTabs::sortTabs(SortOrder order)
{
    struct Entry
    {
        QWidget *page;
        QString name;
        DocumentTabInfo info;
    };
    std::vector<Entry> entries;
    for (int i = 0; i < count(); ++i)
        entries.push_back({widget(i), tabText(i), info(i)});
    QCollator collator;
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    // Numbers by value ("file9" before "file10").
    const auto natural = [&](const QString &a, const QString &b) { return naturalCompare(a, b, collator); };
    const auto byName = [&](const Entry &a, const Entry &b) { return natural(a.name, b.name) < 0; };
    const auto suffix = [](const Entry &e) { return QFileInfo(e.name).suffix().toLower(); };
    const auto less = [&](const Entry &a, const Entry &b) {
        if (a.info.pinned != b.info.pinned)
            return a.info.pinned;
        switch (order) {
        case SortOrder::Name:
            return byName(a, b);
        case SortOrder::Type: {
            const int c = collator.compare(suffix(a), suffix(b));
            return c != 0 ? c < 0 : byName(a, b);
        }
        case SortOrder::Path: {
            // Untitled documents (no path) last.
            if (a.info.path.isEmpty() != b.info.path.isEmpty())
                return b.info.path.isEmpty();
            const int c = natural(a.info.path, b.info.path);
            return c != 0 ? c < 0 : byName(a, b);
        }
        case SortOrder::Opened:
            return a.info.opened < b.info.opened;
        case SortOrder::LastUsed:
            return a.info.lastUsed > b.info.lastUsed;
        case SortOrder::Modified:
            return a.info.modified && !b.info.modified;
        }
        return false;
    };
    std::stable_sort(entries.begin(), entries.end(), less);
    for (int target = 0; target < int(entries.size()); ++target) {
        const int from = indexOf(entries[size_t(target)].page);
        if (from != target)
            tabBar()->moveTab(from, target);
    }
    changed();
    m_bar->ensureVisible(currentIndex());
}

void DocumentTabs::tabInserted(int index)
{
    QTabWidget::tabInserted(index);
    DocumentTabInfo tab = info(index);
    if (tab.opened == 0) {
        tab.opened = ++m_serial;
        tabBar()->setTabData(index, QVariant::fromValue(tab));
    }
    // A new tab never lands between pinned ones.
    int pinned = 0;
    for (int i = 0; i < count(); ++i) {
        if (i != index && isPinned(i))
            ++pinned;
    }
    if (!tab.pinned && index < pinned)
        tabBar()->moveTab(index, pinned);
    changed();
}

void DocumentTabs::tabRemoved(int index)
{
    QTabWidget::tabRemoved(index);
    changed();
}

void DocumentTabs::changed()
{
    m_bar->relayout();
}

// ---------------------------------------------------------------- DocumentTabBar

DocumentTabBar::DocumentTabBar(DocumentTabs *tabs)
    : QWidget(tabs->parentWidget())
    , m_tabs(tabs)
    , m_left(new QToolButton(this))
    , m_right(new QToolButton(this))
    , m_list(new QToolButton(this))
    , m_listMenu(new QMenu(this))
{
    setObjectName(QStringLiteral("documentTabBar"));
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setAttribute(Qt::WA_OpaquePaintEvent);
    const auto setUp = [](QToolButton *button, Qt::ArrowType arrow, const QString &name, const QString &tip) {
        button->setObjectName(name);
        button->setArrowType(arrow);
        button->setAutoRaise(true);
        button->setToolTip(tip);
        button->setFocusPolicy(Qt::NoFocus);
    };
    setUp(m_left, Qt::LeftArrow, QStringLiteral("scrollTabsLeft"), tr("Scroll the tabs to the left"));
    setUp(m_right, Qt::RightArrow, QStringLiteral("scrollTabsRight"), tr("Scroll the tabs to the right"));
    setUp(m_list, Qt::DownArrow, QStringLiteral("tabList"), tr("All open documents"));
    m_left->setAutoRepeat(true);
    m_right->setAutoRepeat(true);
    m_list->setPopupMode(QToolButton::InstantPopup);
    m_list->setMenu(m_listMenu);
    m_list->setStyleSheet(QStringLiteral("QToolButton::menu-indicator { image: none; }"));
    connect(m_left, &QToolButton::clicked, this, [this] { scrollByTabs(-1); });
    connect(m_right, &QToolButton::clicked, this, [this] { scrollByTabs(1); });
    connect(m_listMenu, &QMenu::aboutToShow, this, &DocumentTabBar::fillListMenu);
    relayout();
}

int DocumentTabBar::tabWidth(int index) const
{
    return kPadLeft + kIconWidth + kIconGap + fontMetrics().horizontalAdvance(m_tabs->tabText(index)) + kTextGap
           + kButton + kPadRight;
}

void DocumentTabBar::relayout()
{
    const QFontMetrics metrics = fontMetrics();
    m_height = std::max(metrics.height() + 14, 28);
    m_widths.clear();
    m_pinnedWidth = 0;
    int unpinned = 0;
    for (int i = 0; i < m_tabs->count(); ++i) {
        m_widths.push_back(tabWidth(i));
        (m_tabs->isPinned(i) ? m_pinnedWidth : unpinned) += m_widths.back();
    }
    updateButtons();
    const int visible = std::max(0, scrollArea().width());
    m_maxOffset = std::max(0, unpinned - visible);
    m_offset = std::clamp(m_offset, 0, m_maxOffset);
    m_left->setEnabled(m_offset > 0);
    m_right->setEnabled(m_offset < m_maxOffset);
    updateGeometry();
    update();
}

void DocumentTabBar::updateButtons()
{
    const int button = m_height - 6;
    int unpinned = 0;
    for (int i = 0; i < int(m_widths.size()); ++i) {
        if (!m_tabs->isPinned(i))
            unpinned += m_widths[size_t(i)];
    }
    // The arrows only appear when the tabs do not fit.
    const int withoutArrows = width() - button - m_pinnedWidth;
    const bool overflow = unpinned > withoutArrows;
    m_left->setVisible(overflow);
    m_right->setVisible(overflow);
    int x = width() - button;
    m_list->setGeometry(x, 3, button, button);
    if (overflow) {
        x -= button;
        m_right->setGeometry(x, 3, button, button);
        x -= button;
        m_left->setGeometry(x, 3, button, button);
    }
}

QRect DocumentTabBar::scrollArea() const
{
    int right = m_list->geometry().left();
    if (m_left->isVisibleTo(this))
        right = m_left->geometry().left();
    return QRect(m_pinnedWidth, 0, std::max(0, right - m_pinnedWidth), m_height);
}

QRect DocumentTabBar::tabRect(int index) const
{
    if (index < 0 || index >= int(m_widths.size()))
        return {};
    int x = 0;
    const bool pinned = m_tabs->isPinned(index);
    for (int i = 0; i < index; ++i) {
        if (m_tabs->isPinned(i) == pinned)
            x += m_widths[size_t(i)];
    }
    if (!pinned)
        x += m_pinnedWidth - m_offset;
    return QRect(x, 0, m_widths[size_t(index)], m_height);
}

QRect DocumentTabBar::buttonRect(int index) const
{
    const QRect tab = tabRect(index);
    if (tab.isEmpty())
        return {};
    return QRect(tab.right() + 1 - kPadRight - kButton, tab.top() + kStatusLine + (tab.height() - kStatusLine - kButton) / 2,
                 kButton, kButton);
}

int DocumentTabBar::tabAt(const QPoint &pos) const
{
    for (int i = 0; i < int(m_widths.size()); ++i) {
        const QRect rect = tabRect(i);
        if (!rect.contains(pos))
            continue;
        // Unpinned tabs are hidden below the pinned ones and the buttons.
        if (!m_tabs->isPinned(i) && !scrollArea().contains(pos))
            continue;
        return i;
    }
    return -1;
}

void DocumentTabBar::setScrollOffset(int offset)
{
    offset = std::clamp(offset, 0, m_maxOffset);
    if (offset == m_offset)
        return;
    m_offset = offset;
    m_left->setEnabled(m_offset > 0);
    m_right->setEnabled(m_offset < m_maxOffset);
    update();
}

void DocumentTabBar::ensureVisible(int index)
{
    if (index < 0 || index >= int(m_widths.size()) || m_tabs->isPinned(index))
        return;
    const QRect rect = tabRect(index);
    const QRect area = scrollArea();
    if (rect.left() < area.left())
        setScrollOffset(m_offset - (area.left() - rect.left()));
    else if (rect.right() > area.right())
        setScrollOffset(m_offset + std::min(rect.right() - area.right(), rect.left() - area.left()));
}

void DocumentTabBar::scrollByTabs(int steps)
{
    // To the next tab edge, so a tab is never left half visible at the start.
    std::vector<int> edges; // offsets that put a tab's left edge at the area's left edge
    int x = 0;
    for (int i = 0; i < int(m_widths.size()); ++i) {
        if (m_tabs->isPinned(i))
            continue;
        edges.push_back(x);
        x += m_widths[size_t(i)];
    }
    int target = m_offset;
    if (steps > 0) {
        const auto next = std::upper_bound(edges.begin(), edges.end(), m_offset);
        target = next == edges.end() ? m_maxOffset : *next;
    } else {
        const auto previous = std::lower_bound(edges.begin(), edges.end(), m_offset);
        target = previous == edges.begin() ? 0 : *(previous - 1);
    }
    setScrollOffset(target);
}

QString DocumentTabBar::toolTipFor(int index) const
{
    // Name, path, and every state with the color its line has, so the colors are learnt.
    const DocumentTabInfo tab = m_tabs->info(index);
    QStringList lines{QStringLiteral("<b>%1</b>").arg(m_tabs->tabText(index).toHtmlEscaped())};
    lines << (tab.path.isEmpty() ? tr("Not saved yet") : QDir::toNativeSeparators(tab.path).toHtmlEscaped());
    const auto state = [&lines](const QColor &color, const QString &text) {
        lines << QStringLiteral("<span style=\"color:%1\">&#9632;</span>&nbsp;%2").arg(color.name(), text.toHtmlEscaped());
    };
    if (tab.changedOutside)
        state(QColor(0xE8, 0x8B, 0x00), tr("Changed by another program"));
    if (tab.modified)
        state(QColor(0xD9, 0x30, 0x25), tr("Unsaved changes"));
    if (tab.readOnly)
        state(QColor(0x8A, 0x8A, 0x8A), tr("Read-only"));
    if (!tab.changedOutside && !tab.modified && !tab.path.isEmpty())
        lines << tr("Saved");
    if (index == m_tabs->currentIndex() && !tab.changedOutside && !tab.modified && !tab.readOnly)
        state(palette().color(QPalette::Highlight), tr("Current tab"));
    if (tab.pinned)
        lines << tr("Pinned (stays on the left; the pin unpins it)");
    return lines.join(QStringLiteral("<br>"));
}

QColor DocumentTabBar::statusColor(int index) const
{
    const DocumentTabInfo tab = m_tabs->info(index);
    if (tab.changedOutside)
        return QColor(0xE8, 0x8B, 0x00);
    if (tab.modified)
        return QColor(0xD9, 0x30, 0x25);
    if (tab.readOnly)
        return QColor(0x8A, 0x8A, 0x8A);
    if (index == m_tabs->currentIndex())
        return palette().color(QPalette::Highlight);
    return {};
}

QSize DocumentTabBar::sizeHint() const
{
    return QSize(400, m_height);
}

QSize DocumentTabBar::minimumSizeHint() const
{
    return QSize(100, m_height);
}

void DocumentTabBar::paintTab(QPainter &painter, int index, const QRect &rect) const
{
    const QPalette &pal = palette();
    const bool current = index == m_tabs->currentIndex();
    const bool hover = index == m_hover;
    const DocumentTabInfo tab = m_tabs->info(index);
    const QColor bar = mix(pal.color(QPalette::Window), pal.color(QPalette::Dark), 0.12);
    const QColor base = pal.color(QPalette::Base);
    const QColor text = pal.color(QPalette::WindowText);
    // The current tab stands out in both themes: a tint of the highlight color (in a dark
    // theme Base and Window are nearly the same), its own frame, full-contrast text.
    const bool dark = text.lightnessF() > base.lightnessF();
    const QColor currentBack = mix(base, pal.color(QPalette::Highlight), dark ? 0.24 : 0.10);

    painter.fillRect(rect, current ? currentBack : hover ? mix(bar, base, 0.55) : bar);
    if (const QColor line = statusColor(index); line.isValid())
        painter.fillRect(QRect(rect.left(), rect.top(), rect.width(), kStatusLine), line);
    if (current) {
        const QColor frame = mix(currentBack, text, 0.35);
        painter.fillRect(QRect(rect.left(), rect.top(), 1, rect.height()), frame);
        painter.fillRect(QRect(rect.right(), rect.top(), 1, rect.height()), frame);
    } else {
        painter.fillRect(QRect(rect.right(), rect.top() + 7, 1, rect.height() - 12), mix(bar, text, 0.25));
        painter.fillRect(QRect(rect.left(), rect.bottom(), rect.width(), 1), mix(bar, text, 0.18));
    }

    // Document icon: a page with a folded corner; red while there are unsaved changes.
    const int top = rect.top() + kStatusLine + (rect.height() - kStatusLine - kIconHeight) / 2;
    const QRectF page(rect.left() + kPadLeft + 0.5, top + 0.5, kIconWidth - 1, kIconHeight - 1);
    const qreal fold = 3.5;
    QPainterPath shape;
    shape.moveTo(page.topLeft());
    shape.lineTo(page.right() - fold, page.top());
    shape.lineTo(page.right(), page.top() + fold);
    shape.lineTo(page.bottomRight());
    shape.lineTo(page.bottomLeft());
    shape.closeSubpath();
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    const QColor red(0xD9, 0x30, 0x25);
    painter.setPen(QPen(tab.modified ? red.darker(125) : mix(base, text, 0.55), 1));
    painter.setBrush(tab.modified ? red : base);
    painter.drawPath(shape);
    painter.setPen(QPen(tab.modified ? QColor(255, 255, 255, 200) : mix(base, text, 0.4), 1));
    for (int line = 0; line < 3; ++line) {
        const qreal y = page.top() + 5.5 + line * 2.5;
        painter.drawLine(QPointF(page.left() + 2.5, y), QPointF(page.right() - 2.5, y));
    }
    painter.restore();

    // The full name.
    const int textLeft = rect.left() + kPadLeft + kIconWidth + kIconGap;
    QColor nameColor = text;
    if (!current && !hover)
        nameColor.setAlphaF(0.65f);
    painter.setPen(nameColor);
    painter.drawText(QRect(textLeft, rect.top() + kStatusLine, rect.width(), rect.height() - kStatusLine),
                     Qt::AlignLeft | Qt::AlignVCenter, m_tabs->tabText(index));

    // Close button, or the pin of a pinned tab (clicking it unpins).
    const QRect button = buttonRect(index).translated(rect.left() - tabRect(index).left(), 0);
    const bool buttonHover = hover && m_hoverButton;
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    if (buttonHover) {
        QColor back = text;
        back.setAlphaF(0.15f);
        painter.setPen(Qt::NoPen);
        painter.setBrush(back);
        painter.drawRoundedRect(QRectF(button).adjusted(0.5, 0.5, -0.5, -0.5), 3, 3);
    }
    const QPointF c = QRectF(button).center();
    if (tab.pinned) {
        const QColor pin = pal.color(QPalette::Highlight);
        painter.translate(c);
        painter.rotate(45);
        painter.setPen(Qt::NoPen);
        painter.setBrush(pin);
        painter.drawRoundedRect(QRectF(-2.5, -6, 5, 6), 1, 1); // body
        painter.drawRect(QRectF(-4.5, -0.5, 9, 1.5));           // plate
        painter.setPen(QPen(pin, 1.2));
        painter.drawLine(QPointF(0, 1), QPointF(0, 6));         // needle
    } else if (current || hover || tab.modified) {
        QColor cross = text;
        cross.setAlphaF(buttonHover ? 1.0f : 0.6f);
        painter.setPen(QPen(cross, 1.4, Qt::SolidLine, Qt::RoundCap));
        const qreal r = 3.5;
        painter.drawLine(c + QPointF(-r, -r), c + QPointF(r, r));
        painter.drawLine(c + QPointF(-r, r), c + QPointF(r, -r));
    }
    painter.restore();
}

void DocumentTabBar::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    const QPalette &pal = palette();
    const QColor bar = mix(pal.color(QPalette::Window), pal.color(QPalette::Dark), 0.12);
    painter.fillRect(rect(), bar);
    painter.fillRect(QRect(0, height() - 1, width(), 1), mix(bar, pal.color(QPalette::WindowText), 0.18));
    const int dragged = m_dragging ? m_pressed : -1;

    // Unpinned tabs, clipped to the scroll area; then the pinned ones on top.
    painter.save();
    painter.setClipRect(scrollArea());
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (!m_tabs->isPinned(i) && i != dragged) {
            const QRect rect = tabRect(i);
            if (rect.intersects(scrollArea()))
                paintTab(painter, i, rect);
        }
    }
    painter.restore();
    for (int i = 0; i < m_tabs->count() && m_tabs->isPinned(i); ++i) {
        if (i != dragged)
            paintTab(painter, i, tabRect(i));
    }
    if (dragged >= 0) {
        QRect rect = tabRect(dragged);
        rect.moveLeft(m_dragX);
        painter.setOpacity(0.92);
        paintTab(painter, dragged, rect);
    }
}

void DocumentTabBar::resizeEvent(QResizeEvent *)
{
    relayout();
    ensureVisible(m_tabs->currentIndex());
}

void DocumentTabBar::mousePressEvent(QMouseEvent *event)
{
    const int index = tabAt(event->position().toPoint());
    if (event->button() == Qt::MiddleButton) {
        if (index >= 0)
            emit closeRequested(index);
        return;
    }
    if (event->button() != Qt::LeftButton || index < 0)
        return;
    m_pressPos = event->position().toPoint();
    m_pressedButton = buttonRect(index).contains(m_pressPos);
    if (!m_pressedButton)
        m_tabs->setCurrentIndex(index); // may scroll it into view (and load a restored tab)
    m_pressed = index;
    m_grabX = m_pressPos.x() - tabRect(index).left();
    m_dragX = tabRect(index).left();
}

void DocumentTabBar::mouseMoveEvent(QMouseEvent *event)
{
    const QPoint pos = event->position().toPoint();
    if (m_pressed >= 0 && !m_pressedButton && (event->buttons() & Qt::LeftButton)) {
        if (!m_dragging && (pos - m_pressPos).manhattanLength() >= QApplication::startDragDistance())
            m_dragging = true;
        if (m_dragging) {
            const bool pinned = m_tabs->isPinned(m_pressed);
            // The dragged tab stays within its group.
            const QRect area = pinned ? QRect(0, 0, m_pinnedWidth, height()) : scrollArea();
            const int w = m_widths[size_t(m_pressed)];
            m_dragX = std::clamp(pos.x() - m_grabX, area.left(), std::max(area.left(), area.right() + 1 - w));
            // Scroll when dragged to an edge of the scroll area.
            if (!pinned && pos.x() > area.right() - 10)
                setScrollOffset(m_offset + 12);
            else if (!pinned && pos.x() < area.left() + 10)
                setScrollOffset(m_offset - 12);
            // Swap with a neighbor once the dragged tab's center passes the neighbor's center.
            const int center = m_dragX + w / 2;
            while (m_pressed + 1 < m_tabs->count() && m_tabs->isPinned(m_pressed + 1) == pinned
                   && center > tabRect(m_pressed + 1).center().x()) {
                m_tabs->moveTab(m_pressed, m_pressed + 1);
                ++m_pressed;
            }
            while (m_pressed > 0 && m_tabs->isPinned(m_pressed - 1) == pinned
                   && center < tabRect(m_pressed - 1).center().x()) {
                m_tabs->moveTab(m_pressed, m_pressed - 1);
                --m_pressed;
            }
            update();
            return;
        }
    }
    const int hover = tabAt(pos);
    const bool hoverButton = hover >= 0 && buttonRect(hover).contains(pos);
    if (hover != m_hover || hoverButton != m_hoverButton) {
        m_hover = hover;
        m_hoverButton = hoverButton;
        update();
    }
}

void DocumentTabBar::mouseReleaseEvent(QMouseEvent *event)
{
    const int pressed = m_pressed;
    const bool wasButton = m_pressedButton;
    const bool wasDragging = m_dragging;
    m_pressed = -1;
    m_pressedButton = false;
    m_dragging = false;
    if (wasDragging) {
        update();
        return;
    }
    if (event->button() != Qt::LeftButton || pressed < 0 || !wasButton)
        return;
    if (tabAt(event->position().toPoint()) != pressed || !buttonRect(pressed).contains(event->position().toPoint()))
        return;
    if (m_tabs->isPinned(pressed))
        m_tabs->setPinned(pressed, false);
    else
        emit closeRequested(pressed);
}

void DocumentTabBar::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && tabAt(event->position().toPoint()) < 0)
        emit m_tabs->newDocumentRequested();
}

void DocumentTabBar::wheelEvent(QWheelEvent *event)
{
    const QPoint delta = event->angleDelta();
    const int steps = delta.x() != 0 ? delta.x() : delta.y();
    setScrollOffset(m_offset - steps / 2);
    event->accept();
}

void DocumentTabBar::leaveEvent(QEvent *)
{
    m_hover = -1;
    m_hoverButton = false;
    update();
}

void DocumentTabBar::contextMenuEvent(QContextMenuEvent *event)
{
    emit m_tabs->contextMenuRequested(tabAt(event->pos()), event->globalPos());
}

bool DocumentTabBar::event(QEvent *event)
{
    if (event->type() == QEvent::ToolTip) {
        auto *help = static_cast<QHelpEvent *>(event);
        const int index = tabAt(help->pos());
        if (index < 0) {
            QToolTip::hideText();
            event->ignore();
            return true;
        }
        QToolTip::showText(help->globalPos(), toolTipFor(index), this, tabRect(index));
        return true;
    }
    return QWidget::event(event);
}

void DocumentTabBar::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange)
        relayout();
    QWidget::changeEvent(event);
}

void DocumentTabBar::fillListMenu()
{
    m_listMenu->clear();
    for (int i = 0; i < m_tabs->count(); ++i) {
        QAction *action = m_listMenu->addAction(m_tabs->tabText(i));
        action->setCheckable(true);
        action->setChecked(i == m_tabs->currentIndex());
        const DocumentTabInfo tab = m_tabs->info(i);
        action->setToolTip(tab.path);
        QWidget *page = m_tabs->widget(i);
        connect(action, &QAction::triggered, this, [this, page] { m_tabs->setCurrentWidget(page); });
    }
}

} // namespace wplus
