#include "MarkerActions.h"

#include "NotesStore.h"
#include "core/Document.h"
#include "core/TextMarks.h"
#include "editor/ColorPicker.h"
#include "editor/EditorView.h"

#include <QAction>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>

namespace wplus {

MarkerActions::MarkerActions(std::function<EditorView *()> currentView, NotesStore *store, QWidget *parent)
    : QObject(parent)
    , m_currentView(std::move(currentView))
    , m_store(store)
    , m_parent(parent)
    , m_menu(new QMenu(tr("M&arkers"), parent))
    , m_color(QColor::fromRgba(0x66FFC400))
{
    m_menu->setObjectName(QStringLiteral("markersMenu"));
    const auto make = [this](const QString &name, const QString &text, const QKeySequence &shortcut, auto slot) {
        auto *action = new QAction(text, m_parent);
        action->setObjectName(name);
        action->setShortcut(shortcut);
        m_parent->addAction(action);
        connect(action, &QAction::triggered, this, slot);
        return action;
    };
    m_mark = make(QStringLiteral("markSelection"), tr("&Mark Selection"), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_K),
                  [this] { markSelection(); });
    m_markWith = make(QStringLiteral("markSelectionWithColor"), tr("Mark Selection with &Color..."), {},
                      [this] { chooseColorAndMark(); });
    m_remove = make(QStringLiteral("removeMarkers"), tr("&Remove Markers Here"), {}, [this] { removeMarkersInSelection(); });
    m_next = make(QStringLiteral("nextMarker"), tr("&Next Marker"), {}, [this] { gotoMarker(true); });
    m_previous = make(QStringLiteral("previousMarker"), tr("&Previous Marker"), {}, [this] { gotoMarker(false); });
    m_removeAll = make(QStringLiteral("removeAllMarkers"), tr("Remove &All Markers..."), {}, [this] { removeAllMarkers(); });
    m_menu->addActions({m_mark, m_markWith, m_remove});
    m_menu->addSeparator();
    m_menu->addActions({m_next, m_previous});
    m_menu->addSeparator();
    m_menu->addAction(m_removeAll);
    connect(m_menu, &QMenu::aboutToShow, this, &MarkerActions::updateActions);
    updateIcon();
}

void MarkerActions::setColor(const QColor &color)
{
    if (!color.isValid() || color == m_color)
        return;
    m_color = color;
    updateIcon();
}

void MarkerActions::updateIcon()
{
    QPixmap swatch(16, 16);
    swatch.fill(Qt::transparent);
    QPainter painter(&swatch);
    painter.fillRect(QRect(1, 1, 14, 14), Qt::white); // the color as it looks on paper
    painter.fillRect(QRect(1, 1, 14, 14), m_color);
    painter.setPen(QColor(0, 0, 0, 90));
    painter.drawRect(QRect(1, 1, 13, 13));
    painter.end();
    m_mark->setIcon(QIcon(swatch));
}

QString MarkerActions::markSelection()
{
    return markSelectionWith(m_color);
}

QString MarkerActions::markSelectionWith(const QColor &color)
{
    EditorView *view = m_currentView();
    if (!view || !color.isValid())
        return {};
    if (!view->hasSelection()) {
        emit message(tr("Select the text to mark first."));
        return {};
    }
    if (color != m_color) {
        setColor(color);
        emit colorChanged(color);
    }
    TextMarks *marks = view->document()->marks();
    const qint64 start = view->selectionStart();
    const qint64 end = std::max(view->anchorPosition(), view->caretPosition());
    // A new marker replaces the ones it covers, like a pen over a pen.
    std::vector<TextNote> kept;
    bool covered = false;
    for (const TextNote &marker : marks->markers()) {
        if (marker.start >= start && marker.end <= end) {
            covered = true;
            continue;
        }
        kept.push_back(marker);
    }
    if (covered) {
        // setMarkers() is no user change: the new marker below saves all of it.
        marks->setMarkers(std::move(kept));
    }
    TextNote marker;
    marker.start = start;
    marker.end = end;
    marker.color = color.rgba();
    marker.author = m_store ? m_store->author() : QString();
    return marks->addMarker(marker);
}

void MarkerActions::chooseColorAndMark()
{
    if (!m_currentView())
        return;
    const std::optional<QColor> color = ColorDialog::getColor(m_color, m_parent, tr("Marker Color"), true);
    if (color)
        markSelectionWith(*color);
}

int MarkerActions::removeMarkersInSelection()
{
    EditorView *view = m_currentView();
    if (!view)
        return 0;
    const qint64 start = view->selectionStart();
    const qint64 end = std::max(view->anchorPosition(), view->caretPosition());
    const int removed = view->document()->marks()->removeMarkersIn(start, end);
    if (removed == 0)
        emit message(tr("There is no marker here."));
    return removed;
}

void MarkerActions::gotoMarker(bool forward)
{
    EditorView *view = m_currentView();
    if (!view)
        return;
    TextMarks *marks = view->document()->marks();
    const qint64 from = forward ? view->caretPosition() : view->selectionStart();
    const qint64 target = marks->nextMarker(from, forward);
    if (target < 0) {
        emit message(tr("There are no markers."));
        return;
    }
    for (const TextNote *marker : marks->markersIn(target, target + 1)) {
        if (marker->start == target) {
            view->setSelection(marker->start, marker->end);
            return;
        }
    }
    view->setSelection(target, target);
}

void MarkerActions::removeAllMarkers()
{
    EditorView *view = m_currentView();
    if (!view || view->document()->marks()->markers().empty())
        return;
    const int count = int(view->document()->marks()->markers().size());
    if (QMessageBox::question(m_parent, tr("Remove All Markers"),
                              tr("Remove all %n marker(s) of this file? They are removed from the marker files too.", nullptr, count))
        != QMessageBox::Yes)
        return;
    view->document()->marks()->clearMarkers();
}

void MarkerActions::updateActions()
{
    EditorView *view = m_currentView();
    const bool any = view && !view->document()->marks()->markers().empty();
    bool here = false;
    if (view && any) {
        const qint64 start = view->selectionStart();
        const qint64 end = std::max(view->anchorPosition(), view->caretPosition());
        here = !view->document()->marks()->markersIn(start, std::max(end, start)).empty();
    }
    m_mark->setEnabled(view != nullptr); // without a selection it says so
    m_markWith->setEnabled(view != nullptr);
    m_remove->setEnabled(here);
    m_next->setEnabled(any);
    m_previous->setEnabled(any);
    m_removeAll->setEnabled(any);
}

} // namespace wplus
