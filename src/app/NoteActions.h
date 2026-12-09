#pragma once

#include <QObject>

#include <functional>

class QAction;
class QMenu;
class QWidget;

namespace wplus {

class DocumentPage;
class EditorView;
class NotesColumn;
class NotesStore;

// Notes: the menu Edit > Notes and what its entries do on the current document, in the
// text view or the hex view, whichever has the caret. The notes live in the document
// (TextMarks), the files behind them in NotesStore.
class NoteActions : public QObject
{
    Q_OBJECT

public:
    NoteActions(std::function<EditorView *()> currentView, std::function<DocumentPage *()> currentPage,
                NotesStore *store, QWidget *parent);

    QMenu *menu() const { return m_menu; }
    QAction *addAction() const { return m_add; }

    QString addNote();      // on the selection or at the caret; returns its id
    void editNote();        // the note at the caret (or the one selected in the column)
    void deleteNote();
    void gotoNote(bool forward);
    void deleteAllNotes();  // asks first
    void updateActions();

signals:
    void message(const QString &text);

private:
    NotesColumn *column() const;  // the current view's column
    QString noteAtCaret() const;

    std::function<EditorView *()> m_currentView;
    std::function<DocumentPage *()> m_currentPage;
    NotesStore *m_store;
    QWidget *m_parent;
    QMenu *m_menu;
    QAction *m_add;
    QAction *m_edit;
    QAction *m_delete;
    QAction *m_next;
    QAction *m_previous;
    QAction *m_deleteAll;
};

} // namespace wplus
