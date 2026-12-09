#pragma once

#include "editor/EditorView.h"

#include <QPointer>
#include <QTimer>
#include <QWidget>

class QLabel;
class QTreeWidget;
class QTreeWidgetItem;

namespace wplus {

// The problems of the current document as a dockable list, one panel per kind:
// spelling and grammar (the same words and rules as the wavy lines in the text) or syntax
// (errors, warnings and, if shown, hints of the format's structure tree). A click selects
// the place in the editor. Made when first shown; while hidden it follows no view and does
// no work. Refreshed a moment after edits, new spelling results or a new tree.
class IssuesPanel : public QWidget
{
    Q_OBJECT

public:
    enum class Kind { Spelling, Syntax };
    static constexpr int kMaxItems = 5000;
    static constexpr qint64 kMaxSpellingBytes = 4 * 1024 * 1024; // the spelling list reads this much
    static constexpr int kDelayMs = 300;

    explicit IssuesPanel(Kind kind, QWidget *parent = nullptr);

    Kind kind() const { return m_kind; }
    void setView(EditorView *view); // nullptr: empty, no work
    EditorView *view() const { return m_view; }
    void refreshNow(); // without the delay (tests)

    QTreeWidget *tree() const { return m_tree; }
    QLabel *summary() const { return m_summary; }

private:
    void schedule();
    void refresh();
    void jumpTo(QTreeWidgetItem *item);
    void watchSpelling(); // the view's spell service may arrive after the start

    Kind m_kind;
    QLabel *m_summary;
    QTreeWidget *m_tree;
    QPointer<EditorView> m_view;
    QPointer<SpellService> m_watchedSpelling;
    QList<QMetaObject::Connection> m_connections;
    QMetaObject::Connection m_spellConnection;
    QTimer m_timer;
};

} // namespace wplus
