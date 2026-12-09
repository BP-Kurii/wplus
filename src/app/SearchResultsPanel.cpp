#include "SearchResultsPanel.h"

#include "editor/DisplayFilterSet.h"

#include <QApplication>
#include <QDir>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace wplus {

namespace {

constexpr int kResultIndexRole = Qt::UserRole + 1; // index into m_results, -1 for groups
constexpr int kMatchStartRole = Qt::UserRole + 2;  // position of the match in the item text
constexpr int kMatchLengthRole = Qt::UserRole + 3;

// Draws the matched part of a result line in bold.
class ResultDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const QVariant start = index.data(kMatchStartRole);
        if (!start.isValid())
            return QStyledItemDelegate::paint(painter, option, index);

        QStyleOptionViewItem item = option;
        initStyleOption(&item, index);
        const QString text = item.text;
        item.text.clear();
        QStyle *style = item.widget ? item.widget->style() : QApplication::style();
        style->drawControl(QStyle::CE_ItemViewItem, &item, painter, item.widget);

        const QRect area = style->subElementRect(QStyle::SE_ItemViewItemText, &item, item.widget).adjusted(2, 0, -2, 0);
        const qsizetype matchStart = std::clamp<qsizetype>(start.toLongLong(), 0, text.size());
        const qsizetype matchLength = std::clamp<qsizetype>(index.data(kMatchLengthRole).toLongLong(), 0,
                                                            text.size() - matchStart);
        const QString parts[] = {text.left(matchStart), text.mid(matchStart, matchLength),
                                 text.mid(matchStart + matchLength)};
        QFont bold = item.font;
        bold.setBold(true);

        painter->save();
        painter->setPen(item.palette.color(item.state & QStyle::State_Selected ? QPalette::HighlightedText
                                                                               : QPalette::Text));
        int x = area.left();
        for (int i = 0; i < 3 && x < area.right(); ++i) {
            const QFont &font = i == 1 ? bold : item.font;
            painter->setFont(font);
            const QString part = QFontMetrics(font).elidedText(parts[i], Qt::ElideRight, area.right() - x);
            painter->drawText(QRect(x, area.top(), area.right() - x, area.height()), Qt::AlignVCenter | Qt::AlignLeft,
                              part);
            x += QFontMetrics(font).horizontalAdvance(part);
        }
        painter->restore();
    }
};

} // namespace

SearchResultsPanel::SearchResultsPanel(QWidget *parent)
    : QDockWidget(tr("Search Results"), parent)
    , m_tree(new QTreeWidget)
    , m_summary(new QLabel)
    , m_cancel(new QToolButton)
{
    setObjectName(QStringLiteral("searchResultsPanel"));
    m_tree->setHeaderHidden(true);
    m_tree->setUniformRowHeights(true);
    m_tree->setItemDelegate(new ResultDelegate(m_tree));
    connect(m_tree, &QTreeWidget::itemActivated, this, &SearchResultsPanel::activate);

    m_cancel->setText(tr("Cancel"));
    m_cancel->setVisible(false);
    connect(m_cancel, &QToolButton::clicked, this, &SearchResultsPanel::cancelRequested);

    auto *header = new QHBoxLayout;
    header->setContentsMargins(4, 2, 4, 2);
    header->addWidget(m_summary, 1);
    header->addWidget(m_cancel);

    auto *content = new QWidget;
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addLayout(header);
    layout->addWidget(m_tree, 1);
    setWidget(content);
}

void SearchResultsPanel::begin(const QString &title)
{
    m_tree->clear();
    m_groups.clear();
    m_results.clear();
    m_items.clear();
    m_texts.clear();
    m_textMatch.clear();
    m_stale.clear();
    m_summary->setText(title);
    m_cancel->setVisible(true);
    show();
    raise();
}

QTreeWidgetItem *SearchResultsPanel::groupFor(const SearchResult &result)
{
    const QString key = result.tag ? QStringLiteral("#%1").arg(result.tag) : result.source;
    if (QTreeWidgetItem *group = m_groups.value(key))
        return group;
    auto *group = new QTreeWidgetItem(m_tree, {QDir::toNativeSeparators(result.source)});
    group->setData(0, kResultIndexRole, -1);
    QFont font = group->font(0);
    font.setBold(true);
    group->setFont(0, font);
    group->setExpanded(true);
    m_groups.insert(key, group);
    return group;
}

void SearchResultsPanel::addResults(const QList<SearchResult> &results)
{
    m_tree->setUpdatesEnabled(false);
    for (const SearchResult &result : results) {
        QTreeWidgetItem *group = groupFor(result);
        // Leading blanks (indentation) are noise in the list.
        qsizetype trimmed = 0;
        while (trimmed < result.matchStart && result.lineText.at(trimmed).isSpace())
            ++trimmed;
        // mask() keeps the length, so the match position stays valid.
        const QString lineText = m_filters ? m_filters->mask(result.lineText) : result.lineText;
        auto *item = new QTreeWidgetItem(group);
        item->setData(0, kResultIndexRole, int(m_results.size()));
        item->setData(0, kMatchLengthRole, result.matchLength);
        m_results.push_back(result);
        m_items.push_back(item);
        m_texts.push_back(lineText.mid(trimmed));
        m_textMatch.push_back(result.matchStart - trimmed);
        m_stale.push_back(false);
        updateItem(int(m_results.size()) - 1);
        group->setText(0, QStringLiteral("%1 (%2)").arg(QDir::toNativeSeparators(result.source)).arg(group->childCount()));
    }
    m_tree->setUpdatesEnabled(true);
}

void SearchResultsPanel::updateItem(int index)
{
    const QString prefix = tr("Line %1:").arg(m_results[size_t(index)].line + 1) + QLatin1Char(' ');
    QTreeWidgetItem *item = m_items[size_t(index)];
    item->setText(0, prefix + m_texts[size_t(index)]);
    item->setData(0, kMatchStartRole, prefix.size() + m_textMatch[size_t(index)]);
}

void SearchResultsPanel::markStale(int index)
{
    if (m_stale[size_t(index)])
        return;
    m_stale[size_t(index)] = true;
    QTreeWidgetItem *item = m_items[size_t(index)];
    item->setForeground(0, palette().brush(QPalette::Disabled, QPalette::Text));
    item->setToolTip(0, tr("The text of this match was changed after the search."));
}

void SearchResultsPanel::documentEdited(quintptr tag, qint64 position, qint64 removedLength, qint64 insertedLength,
                                        qint64 lineDelta)
{
    if (tag == 0)
        return;
    const qint64 removedEnd = position + removedLength;
    for (int i = 0; i < int(m_results.size()); ++i) {
        SearchResult &result = m_results[size_t(i)];
        if (result.tag != tag || m_stale[size_t(i)])
            continue;
        if (result.offset >= removedEnd) { // after the edit (also text inserted right before it): it moves
            result.offset += insertedLength - removedLength;
            if (lineDelta != 0) {
                result.line += lineDelta;
                updateItem(i);
            }
        } else if (result.offset + result.length <= position) {
            // before the edit: unchanged
        } else {
            markStale(i); // the edit touches the match
        }
    }
}

void SearchResultsPanel::documentReplaced(quintptr tag)
{
    for (int i = 0; i < int(m_results.size()); ++i) {
        if (m_results[size_t(i)].tag == tag)
            markStale(i);
    }
}

void SearchResultsPanel::setProgress(const QString &text)
{
    m_summary->setText(text);
}

void SearchResultsPanel::finish(const QString &summary)
{
    m_summary->setText(summary);
    m_cancel->setVisible(false);
}

void SearchResultsPanel::activate(QTreeWidgetItem *item)
{
    const int index = item ? item->data(0, kResultIndexRole).toInt() : -1;
    if (index < 0 || index >= int(m_results.size()))
        return;
    if (m_stale[size_t(index)]) {
        m_summary->setText(tr("This match was changed after the search. Search again to update the list."));
        return;
    }
    emit resultActivated(m_results[size_t(index)]);
}

} // namespace wplus
