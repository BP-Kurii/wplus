#include "OutlinePanel.h"

#include "core/Document.h"
#include "core/LineDecoder.h"
#include "editor/DocumentStructure.h"
#include "editor/EditorView.h"

#include <QHeaderView>
#include <QLineEdit>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace wplus {

namespace {

constexpr int kOffsetRole = Qt::UserRole;
constexpr int kNodeRole = Qt::UserRole + 1;

} // namespace

std::vector<OutlineRow> outlineRows(const StructureTree &tree, const std::function<QString(qint64, int)> &name, int maxRows,
                                    bool *fromSymbols, bool *truncated)
{
    std::vector<OutlineRow> rows;
    *truncated = false;
    // Programming languages: their functions and classes; everything else: the nodes.
    *fromSymbols = std::any_of(tree.symbols.begin(), tree.symbols.end(), [](const Symbol &s) {
        return s.kind == Symbol::Kind::Function || s.kind == Symbol::Kind::Method || s.kind == Symbol::Kind::Class;
    });
    if (*fromSymbols) {
        std::vector<const Symbol *> symbols;
        for (const Symbol &symbol : tree.symbols) {
            if (symbol.kind == Symbol::Kind::Function || symbol.kind == Symbol::Kind::Method || symbol.kind == Symbol::Kind::Class)
                symbols.push_back(&symbol);
        }
        std::stable_sort(symbols.begin(), symbols.end(), [](const Symbol *a, const Symbol *b) { return a->offset < b->offset; });
        // Methods under the class whose body (their scope) contains them.
        int lastClass = -1;
        qint64 lastClassEnd = -1;
        for (const Symbol *symbol : symbols) {
            if (int(rows.size()) == maxRows) {
                *truncated = true;
                break;
            }
            OutlineRow row;
            row.label = symbol->name + symbol->detail;
            row.offset = symbol->offset;
            row.kind = symbol->kind == Symbol::Kind::Class    ? OutlineRow::Kind::Class
                       : symbol->kind == Symbol::Kind::Method ? OutlineRow::Kind::Method
                                                              : OutlineRow::Kind::Function;
            if (symbol->kind == Symbol::Kind::Method && lastClass >= 0 && symbol->offset < lastClassEnd)
                row.parent = lastClass;
            if (symbol->kind == Symbol::Kind::Class) {
                // The class body: the innermost node starting after the name.
                lastClassEnd = -1;
                for (const StructureNode &node : tree.nodes) {
                    if (node.start >= symbol->offset && node.kind != StructureNode::Kind::Scalar) {
                        lastClassEnd = node.end;
                        break;
                    }
                }
                lastClass = int(rows.size());
                row.end = lastClassEnd;
            }
            rows.push_back(row);
        }
        return rows;
    }
    QHash<int, int> rowOfNode;
    for (int i = 0; i < int(tree.nodes.size()); ++i) {
        const StructureNode &node = tree.nodes[size_t(i)];
        const bool named = node.nameStart >= 0 && node.nameLength > 0;
        if (node.kind == StructureNode::Kind::Scalar && !named)
            continue; // values of arrays: too many and nothing to read
        if (int(rows.size()) == maxRows) {
            *truncated = true;
            break;
        }
        OutlineRow row;
        if (named)
            row.label = name(node.nameStart, std::min(node.nameLength, 200)).simplified();
        else if (node.parent >= 0 && tree.nodes[size_t(node.parent)].kind == StructureNode::Kind::Array)
            row.label = QStringLiteral("[%1]").arg(node.index);
        else
            row.label = node.kind == StructureNode::Kind::Array ? QStringLiteral("[ ]") : QStringLiteral("{ }");
        if (node.kind == StructureNode::Kind::Object)
            row.detail = QStringLiteral("{%1}").arg(node.childCount);
        else if (node.kind == StructureNode::Kind::Array)
            row.detail = QStringLiteral("[%1]").arg(node.childCount);
        // The nearest ancestor with a row (unnamed values in between are left out).
        for (int up = node.parent; up >= 0 && row.parent < 0; up = tree.nodes[size_t(up)].parent)
            row.parent = rowOfNode.value(up, -1);
        row.offset = named ? node.nameStart : node.start;
        row.end = node.end;
        row.node = i;
        rowOfNode.insert(i, int(rows.size()));
        rows.push_back(row);
    }
    return rows;
}

OutlinePanel::OutlinePanel(QWidget *parent)
    : QWidget(parent)
    , m_filter(new QLineEdit(this))
    , m_tree(new QTreeWidget(this))
{
    setObjectName(QStringLiteral("outlinePanel"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->addWidget(m_filter);
    layout->addWidget(m_tree);
    m_filter->setPlaceholderText(tr("Filter"));
    m_filter->setClearButtonEnabled(true);
    m_tree->setColumnCount(2);
    m_tree->setHeaderHidden(true);
    m_tree->setUniformRowHeights(true);
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    connect(m_filter, &QLineEdit::textChanged, this, &OutlinePanel::applyFilter);
    connect(m_tree, &QTreeWidget::itemClicked, this, &OutlinePanel::jumpTo);
    connect(m_tree, &QTreeWidget::itemActivated, this, &OutlinePanel::jumpTo);
}

void OutlinePanel::setView(EditorView *view)
{
    if (view == m_view)
        return;
    for (const QMetaObject::Connection &connection : std::as_const(m_connections))
        disconnect(connection);
    m_connections.clear();
    m_view = view;
    m_shown.reset();
    if (view) {
        m_connections << connect(view->structure(), &DocumentStructure::structureChanged, this, &OutlinePanel::rebuild)
                      << connect(view, &EditorView::caretPositionChanged, this, &OutlinePanel::followCaret);
    }
    rebuild();
}

QString OutlinePanel::keyOf(const QTreeWidgetItem *item) const
{
    QStringList parts;
    for (; item; item = item->parent())
        parts.prepend(item->text(0));
    return parts.join(QChar(0x1f));
}

void OutlinePanel::rebuild()
{
    const std::shared_ptr<const StructureTree> tree = m_view ? m_view->structure()->tree() : nullptr;
    if (tree && tree == m_shown)
        return;
    // Keep what was expanded, by the labels from the top.
    QSet<QString> expanded;
    const bool hadItems = !m_items.isEmpty() || m_tree->topLevelItemCount() > 0;
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it) {
        if ((*it)->isExpanded())
            expanded.insert(keyOf(*it));
    }
    m_tree->clear();
    m_items.clear();
    m_shown = tree;
    if (!tree || (tree->nodes.empty() && tree->symbols.empty())) {
        auto *empty = new QTreeWidgetItem(m_tree, {m_view ? tr("No outline for this document") : QString()});
        empty->setFlags(Qt::NoItemFlags);
        return;
    }
    const Document *document = m_view->document();
    const Encoding encoding = document->textEncoding();
    bool truncated = false;
    const std::vector<OutlineRow> rows = outlineRows(
        *tree, [document, encoding](qint64 start, int length) { return decodeToString(document->read(start, length), encoding); },
        kMaxItems, &m_fromSymbols, &truncated);
    std::vector<QTreeWidgetItem *> items;
    items.reserve(rows.size());
    for (const OutlineRow &row : rows) {
        const QString detail = row.kind == OutlineRow::Kind::Class    ? tr("class")
                               : row.kind == OutlineRow::Kind::Method ? tr("method")
                               : row.kind == OutlineRow::Kind::Function ? tr("function")
                                                                        : row.detail;
        QTreeWidgetItem *parent = row.parent >= 0 ? items[size_t(row.parent)] : nullptr;
        auto *item = parent ? new QTreeWidgetItem(parent, {row.label, detail}) : new QTreeWidgetItem(m_tree, {row.label, detail});
        item->setData(0, kOffsetRole, row.offset);
        if (row.node >= 0) {
            item->setData(0, kNodeRole, row.node);
            m_items.insert(row.node, item);
        }
        item->setToolTip(0, row.label);
        items.push_back(item);
    }
    if (truncated && !m_fromSymbols) {
        auto *more = new QTreeWidgetItem(m_tree, {tr("… more entries than shown")});
        more->setFlags(Qt::NoItemFlags);
    }
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it) {
        const QString key = keyOf(*it);
        // At first the two outer levels are open; later what the user left open.
        (*it)->setExpanded(hadItems ? expanded.contains(key) : (*it)->parent() == nullptr || !(*it)->parent()->parent());
    }
    applyFilter();
    followCaret();
}

void OutlinePanel::followCaret()
{
    if (!m_view)
        return;
    const qint64 caret = m_view->caretPosition();
    QTreeWidgetItem *current = nullptr;
    if (m_fromSymbols) {
        for (QTreeWidgetItemIterator it(m_tree); *it; ++it) {
            if ((*it)->data(0, kOffsetRole).toLongLong() <= caret)
                current = *it;
        }
    } else if (m_shown) {
        // The innermost node at the caret that has an item.
        for (int node = m_view->structure()->nodeAt(caret); node >= 0 && !current;
             node = node < int(m_shown->nodes.size()) ? m_shown->nodes[size_t(node)].parent : -1)
            current = m_items.value(node);
    }
    if (current && !current->isHidden()) {
        m_tree->setCurrentItem(current);
        m_tree->scrollToItem(current);
    } else {
        m_tree->setCurrentItem(nullptr);
    }
}

void OutlinePanel::applyFilter()
{
    const QString text = m_filter->text().trimmed();
    // An item stays when it or something below it matches.
    std::function<bool(QTreeWidgetItem *)> filter = [&](QTreeWidgetItem *item) {
        bool any = false;
        for (int i = 0; i < item->childCount(); ++i)
            any = filter(item->child(i)) || any;
        const bool match = text.isEmpty() || item->text(0).contains(text, Qt::CaseInsensitive);
        item->setHidden(!(match || any));
        if (!text.isEmpty() && any)
            item->setExpanded(true);
        return match || any;
    };
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i)
        filter(m_tree->topLevelItem(i));
}

void OutlinePanel::jumpTo(QTreeWidgetItem *item)
{
    if (!m_view || !item || !(item->flags() & Qt::ItemIsEnabled))
        return;
    const qint64 offset = std::clamp<qint64>(item->data(0, kOffsetRole).toLongLong(), 0, m_view->document()->size());
    m_view->setSelection(offset, offset);
    m_view->setFocus();
}

} // namespace wplus
