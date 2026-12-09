#include "NoteActions.h"

#include "DocumentPage.h"
#include "NotesStore.h"
#include "core/Document.h"
#include "core/TextMarks.h"
#include "editor/EditorView.h"
#include "editor/HexView.h"
#include "editor/NotesColumn.h"

#include <QAction>
#include <QMenu>
#include <QMessageBox>

namespace wplus {

NoteActions::NoteActions(std::function<EditorView *()> currentView, std::function<DocumentPage *()> currentPage,
                         NotesStore *store, QWidget *parent)
    : QObject(parent)
    , m_currentView(std::move(currentView))
    , m_currentPage(std::move(currentPage))
    , m_store(store)
    , m_parent(parent)
    , m_menu(new QMenu(tr("N&otes"), parent))
{
    m_menu->setObjectName(QStringLiteral("notesMenu"));
    const auto make = [this](const QString &name, const QString &text, const QKeySequence &shortcut, auto slot) {
        auto *action = new QAction(text, m_parent);
        action->setObjectName(name);
        action->setShortcut(shortcut);
        m_parent->addAction(action); // the shortcut works without opening the menu
        connect(action, &QAction::triggered, this, slot);
        return action;
    };
    // Ctrl+Alt+M as in Word.
    m_add = make(QStringLiteral("addNote"), tr("&Add Note..."), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_M), [this] { addNote(); });
    m_edit = make(QStringLiteral("editNote"), tr("&Edit Note"), {}, [this] { editNote(); });
    m_delete = make(QStringLiteral("deleteNote"), tr("&Delete Note"), {}, [this] { deleteNote(); });
    m_next = make(QStringLiteral("nextNote"), tr("&Next Note"), {}, [this] { gotoNote(true); });
    m_previous = make(QStringLiteral("previousNote"), tr("&Previous Note"), {}, [this] { gotoNote(false); });
    m_deleteAll = make(QStringLiteral("deleteAllNotes"), tr("Delete A&ll Notes..."), {}, [this] { deleteAllNotes(); });
    m_menu->addActions({m_add, m_edit, m_delete});
    m_menu->addSeparator();
    m_menu->addActions({m_next, m_previous});
    m_menu->addSeparator();
    m_menu->addAction(m_deleteAll);
    connect(m_menu, &QMenu::aboutToShow, this, &NoteActions::updateActions);
}

NotesColumn *NoteActions::column() const
{
    DocumentPage *page = m_currentPage ? m_currentPage() : nullptr;
    if (page && page->hexActive() && page->hex())
        return page->hex()->notesColumn();
    EditorView *view = m_currentView();
    return view ? view->notesColumn() : nullptr;
}

QString NoteActions::noteAtCaret() const
{
    EditorView *view = m_currentView();
    NotesColumn *notes = column();
    if (!view || !notes)
        return {};
    const QString here = notes->noteAtOffset(view->caretPosition());
    if (!here.isEmpty())
        return here;
    // The one picked in the column, if it is still there.
    const QString current = notes->currentNote();
    return view->document()->marks()->note(current) ? current : QString();
}

QString NoteActions::addNote()
{
    EditorView *view = m_currentView();
    if (!view)
        return {};
    DocumentPage *page = m_currentPage ? m_currentPage() : nullptr;
    if (page && page->hexActive() && page->hex() && page->hex()->document() == view->document())
        return page->hex()->addNote(m_store->author());
    return view->addNote(m_store->author());
}

void NoteActions::editNote()
{
    const QString id = noteAtCaret();
    if (id.isEmpty()) {
        emit message(tr("There is no note at the caret."));
        return;
    }
    column()->editNote(id);
}

void NoteActions::deleteNote()
{
    EditorView *view = m_currentView();
    const QString id = noteAtCaret();
    if (!view || id.isEmpty()) {
        emit message(tr("There is no note at the caret."));
        return;
    }
    view->document()->marks()->removeNote(id);
}

void NoteActions::gotoNote(bool forward)
{
    EditorView *view = m_currentView();
    if (!view)
        return;
    // Backwards from the selection's start: the selected note itself is not "the previous one".
    const qint64 from = forward ? view->caretPosition() : view->selectionStart();
    const qint64 target = view->document()->marks()->nextNote(from, forward);
    if (target < 0) {
        emit message(tr("There are no notes."));
        return;
    }
    // The noted text selected, the note marked in the column.
    for (const TextNote *note : view->document()->marks()->notesIn(target, target + 1)) {
        if (note->start != target)
            continue;
        view->setSelection(note->start, note->end);
        if (NotesColumn *notes = column())
            notes->setCurrentNote(note->id);
        return;
    }
    view->setSelection(target, target);
}

void NoteActions::deleteAllNotes()
{
    EditorView *view = m_currentView();
    if (!view || view->document()->marks()->notes().empty())
        return;
    const int count = int(view->document()->marks()->notes().size());
    if (QMessageBox::question(m_parent, tr("Delete All Notes"),
                              tr("Delete all %n note(s) of this file? They are removed from the notes files too.", nullptr, count))
        != QMessageBox::Yes)
        return;
    view->document()->marks()->clearNotes();
}

void NoteActions::updateActions()
{
    EditorView *view = m_currentView();
    const bool any = view && !view->document()->marks()->notes().empty();
    const bool here = !noteAtCaret().isEmpty();
    m_add->setEnabled(view != nullptr);
    m_edit->setEnabled(here);
    m_delete->setEnabled(here);
    m_next->setEnabled(any);
    m_previous->setEnabled(any);
    m_deleteAll->setEnabled(any);
}

} // namespace wplus
