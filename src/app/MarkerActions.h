#pragma once

#include <QColor>
#include <QObject>

#include <functional>

class QAction;
class QMenu;
class QWidget;

namespace wplus {

class EditorView;
class NotesStore;

// Markers: Edit > Markers. Text marked with any background color, like a highlighter
// pen, kept outside the file in ".marker.wplus" files (NotesStore of kind Markers) and printed.
class MarkerActions : public QObject
{
    Q_OBJECT

public:
    MarkerActions(std::function<EditorView *()> currentView, NotesStore *store, QWidget *parent);

    QMenu *menu() const { return m_menu; }
    QAction *markAction() const { return m_mark; }

    QColor color() const { return m_color; }
    void setColor(const QColor &color); // the color "Mark Selection" uses (the last one chosen)

    QString markSelection();                        // with the current color; returns the id
    QString markSelectionWith(const QColor &color); // and makes it the current one
    void chooseColorAndMark();                      // asks for a color first
    int removeMarkersInSelection();                 // at the caret without a selection
    void gotoMarker(bool forward);
    void removeAllMarkers(); // asks first
    void updateActions();

signals:
    void message(const QString &text);
    void colorChanged(const QColor &color); // chosen by the user: remember it

private:
    void updateIcon();

    std::function<EditorView *()> m_currentView;
    NotesStore *m_store;
    QWidget *m_parent;
    QMenu *m_menu;
    QColor m_color;
    QAction *m_mark;
    QAction *m_markWith;
    QAction *m_remove;
    QAction *m_next;
    QAction *m_previous;
    QAction *m_removeAll;
};

} // namespace wplus
