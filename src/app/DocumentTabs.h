#pragma once

#include <QMetaType>
#include <QTabWidget>
#include <QWidget>

#include <vector>

class QMenu;
class QToolButton;

namespace wplus {

class DocumentTabBar;

// What a tab shows besides its title. Stored as the tab's
// data, so it moves with the tab.
struct DocumentTabInfo
{
    QString path;               // the file, empty for an untitled document
    bool pinned = false;        // stays on the left, survives "Close all"
    bool modified = false;      // unsaved changes: red icon and line
    bool readOnly = false;      // write-protected: grey line
    bool changedOutside = false; // changed by another program, not decided yet: orange line
    quint64 opened = 0;         // opening order
    quint64 lastUsed = 0;       // the higher, the more recently it was the current tab
};

// The document tabs of the main window: a QTabWidget as the model (pages,
// titles, tool tips, current tab) whose own tab bar is hidden; DocumentTabBar draws the
// tabs. Pinned tabs always come first.
class DocumentTabs : public QTabWidget
{
    Q_OBJECT

public:
    enum class SortOrder { Name, Type, Path, Opened, LastUsed, Modified };

    explicit DocumentTabs(QWidget *parent = nullptr);

    // The bar to put above this widget.
    DocumentTabBar *bar() const { return m_bar; }

    DocumentTabInfo info(int index) const;
    void setInfo(int index, const DocumentTabInfo &info);
    // Title (the file name) and path; the tool tip shows the path.
    void setTitle(int index, const QString &title, const QString &path);
    void setModified(int index, bool on);
    void setReadOnly(int index, bool on);
    void setChangedOutside(int index, bool on);

    bool isPinned(int index) const { return info(index).pinned; }
    // Pins or unpins a tab, which moves it to the end of the pinned ones (or right after
    // them). Returns its new index.
    int setPinned(int index, bool on);
    int pinnedCount() const;
    // Moves a tab within its group (pinned or not).
    void moveTab(int from, int to);
    // Sorts pinned and other tabs, each group on its own; the current tab stays current.
    void sortTabs(SortOrder order);

signals:
    // Right click on a tab (index) or on the free part of the bar (-1).
    void contextMenuRequested(int index, const QPoint &globalPos);
    void newDocumentRequested(); // double click on the free part of the bar

protected:
    void tabInserted(int index) override;
    void tabRemoved(int index) override;

private:
    void changed(); // relayout and repaint the bar

    DocumentTabBar *m_bar;
    quint64 m_serial = 0;
};

// The drawn tab bar: full file names (never elided), pinned tabs fixed on the left,
// the others scrolling with arrow buttons and the mouse wheel, a list of all tabs,
// a status line on top, a document icon (red with unsaved changes), close buttons,
// dragging to reorder and middle click to close.
class DocumentTabBar : public QWidget
{
    Q_OBJECT

public:
    explicit DocumentTabBar(DocumentTabs *tabs);

    // Where a tab is drawn now (scrolled; may lie outside the visible area).
    QRect tabRect(int index) const;
    // The close button (or the pin of a pinned tab) of a tab.
    QRect buttonRect(int index) const;
    int tabAt(const QPoint &pos) const; // -1 outside the tabs
    // The part of the bar where unpinned tabs are visible.
    QRect scrollArea() const;
    int scrollOffset() const { return m_offset; }
    int maximumScrollOffset() const { return m_maxOffset; }
    void setScrollOffset(int offset);
    // Scrolls so the tab is completely visible.
    void ensureVisible(int index);
    // The line color for a tab's state (invalid: no line).
    QColor statusColor(int index) const;
    // The tab's tool tip: name, path, its states with their colors.
    QString toolTipFor(int index) const;

    void relayout();
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void closeRequested(int index);

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    bool event(QEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    int tabWidth(int index) const;
    void paintTab(class QPainter &painter, int index, const QRect &rect) const;
    void scrollByTabs(int steps);
    void updateButtons();
    void fillListMenu();

    DocumentTabs *m_tabs;
    QToolButton *m_left;
    QToolButton *m_right;
    QToolButton *m_list;
    QMenu *m_listMenu;
    std::vector<int> m_widths; // per tab
    int m_pinnedWidth = 0;     // the fixed part on the left
    int m_offset = 0;          // scroll offset of the unpinned tabs
    int m_maxOffset = 0;
    int m_height = 28;
    int m_hover = -1;
    bool m_hoverButton = false;
    int m_pressed = -1;        // a tab pressed with the left button
    bool m_pressedButton = false;
    QPoint m_pressPos;
    int m_grabX = 0;           // where in the tab it was grabbed
    bool m_dragging = false;
    int m_dragX = 0;           // left edge of the dragged tab
};

} // namespace wplus

Q_DECLARE_METATYPE(wplus::DocumentTabInfo)
