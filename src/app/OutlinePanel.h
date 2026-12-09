#pragma once

#include "editor/EditorView.h"

#include <QHash>
#include <QPointer>
#include <QSet>
#include <QWidget>

#include <functional>
#include <memory>
#include <vector>

class QLineEdit;
class QTreeWidget;
class QTreeWidgetItem;

namespace wplus {

struct StructureTree;

// One row of an outline: of the panel, and for plugins (PluginHost::documentOutline, 1.45).
struct OutlineRow
{
    enum class Kind { Node, Class, Method, Function };
    QString label;
    QString detail;   // nodes: "{3}" (an object's entries) or "[5]" (an array's)
    Kind kind = Kind::Node;
    int parent = -1;  // the row it is under; -1: at the top
    qint64 offset = 0; // where it starts (a key's name, a function's name)
    qint64 end = -1;  // a node's or a class's end; -1: unknown
    int node = -1;    // index into StructureTree::nodes
};

// The outline of `tree`: the functions, methods and classes of programming languages
// (`*fromSymbols`), else the named nodes and containers. `name(start, length)` decodes document
// bytes. At most `maxRows`; `*truncated` when there were more.
std::vector<OutlineRow> outlineRows(const StructureTree &tree, const std::function<QString(qint64, int)> &name, int maxRows,
                                    bool *fromSymbols, bool *truncated);

// View > Outline: the structure tree of the current document as a side panel:
// keys and elements (JSON, YAML, XML), sections (INI), headings (Markdown); for programming
// languages their functions, methods and classes. A click jumps there; the item at the caret
// is selected while the caret moves. Built from the tree the format makes on its worker
// thread, never by parsing again.
class OutlinePanel : public QWidget
{
    Q_OBJECT

public:
    static constexpr int kMaxItems = 20000;

    explicit OutlinePanel(QWidget *parent = nullptr);

    void setView(EditorView *view); // nullptr: empty
    EditorView *view() const { return m_view; }

    QTreeWidget *tree() const { return m_tree; }
    QLineEdit *filterEdit() const { return m_filter; }

private:
    void rebuild();
    void followCaret();
    void applyFilter();
    void jumpTo(QTreeWidgetItem *item);
    QString keyOf(const QTreeWidgetItem *item) const; // the labels from the top, for keeping expanded items

    QLineEdit *m_filter;
    QTreeWidget *m_tree;
    QPointer<EditorView> m_view;
    QList<QMetaObject::Connection> m_connections;
    std::shared_ptr<const StructureTree> m_shown;
    QHash<int, QTreeWidgetItem *> m_items; // node index -> item
    bool m_fromSymbols = false;
};

} // namespace wplus
