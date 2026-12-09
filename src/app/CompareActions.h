#pragma once

#include <QObject>

#include <functional>

class QAction;
class QActionGroup;
class QMenu;
class QMenuBar;
class QWidget;

namespace wplus {

class ComparePage;

// The "Parallel" menu: shown while a compare tab is the current tab. Next and
// previous difference, copying differences to the other side, comparison options.
class CompareActions : public QObject
{
    Q_OBJECT

public:
    // The menu is inserted into `menuBar` before `before`.
    CompareActions(std::function<ComparePage *()> current, QMenuBar *menuBar, QAction *before, QWidget *parent);

    QMenu *menu() const { return m_menu; }
    // Shows or hides the menu and updates the options for the current tab.
    void update();

signals:
    void message(const QString &text);

private:
    std::function<ComparePage *()> m_current;
    QWidget *m_parent;
    QMenu *m_menu;
    QAction *m_recompare;
    QAction *m_next;
    QAction *m_previous;
    QAction *m_first;
    QAction *m_last;
    QAction *m_copyRight;
    QAction *m_copyLeft;
    QAction *m_copyAllRight;
    QAction *m_copyAllLeft;
    QAction *m_swap;
    QActionGroup *m_whitespace;
    QAction *m_ignoreCase;
    QAction *m_ignoreLineEndings;
    QAction *m_formatted;
    QAction *m_sortKeys;
    QAction *m_bytes;
    QAction *m_alignBytes;
};

} // namespace wplus
