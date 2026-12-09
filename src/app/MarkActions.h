#pragma once

#include <QObject>

#include <functional>

class QAction;
class QMenu;
class QWidget;

namespace wplus {

class EditorView;

// Bookmarks and highlights: the menus Search → Bookmarks and Edit → Highlight
// and what their entries do on the current editor. The marks themselves live in the
// document (Document::marks()).
class MarkActions : public QObject
{
    Q_OBJECT

public:
    MarkActions(std::function<EditorView *()> currentView, QWidget *parent);

    QMenu *bookmarkMenu() const { return m_bookmarkMenu; }
    QMenu *highlightMenu() const { return m_highlightMenu; }

    // --- bookmarks
    void toggleBookmark();
    void gotoBookmark(bool forward);
    void clearBookmarks();
    // The bookmarked lines: copy them, cut them, or delete them (one undo step).
    void copyBookmarkedLines();
    void cutBookmarkedLines();
    void deleteBookmarkedLines();
    void deleteUnmarkedLines();
    // Every line gets a bookmark that had none, and the other way round.
    void invertBookmarks();

    // --- highlights (style 0..4)
    void highlightSelection(int style);
    // All occurrences of the selection (or of the word at the caret), searched in the
    // background; `done` is called when they are highlighted (for tests).
    void highlightAllOccurrences(int style, const std::function<void(int count)> &done = {});
    void removeHighlights(int style); // -1: all
    void gotoHighlight(bool forward);

    // Lines with bookmarks in "Invert" and "Delete unmarked lines" are limited to this.
    static constexpr qint64 kMaxInvertLines = 2'000'000;
    static constexpr int kMaxOccurrences = 100'000;
    static constexpr int kListedBookmarks = 20;

signals:
    // A short message for the status bar.
    void message(const QString &text);

private:
    void fillBookmarkMenu();
    void fillHighlightMenu();
    QByteArray bookmarkedText() const;
    void removeRanges(EditorView *view, const std::vector<std::pair<qint64, qint64>> &ranges);
    QIcon swatch(int style) const;

    std::function<EditorView *()> m_currentView;
    QWidget *m_parent;
    QMenu *m_bookmarkMenu;
    QMenu *m_highlightMenu;
    // Actions with shortcuts; they live as long as this object.
    QAction *m_toggle;
    QAction *m_next;
    QAction *m_previous;
    QAction *m_clear;
    QAction *m_copyLines;
    QAction *m_cutLines;
    QAction *m_deleteLines;
    QAction *m_deleteUnmarked;
    QAction *m_invert;
    QAction *m_highlight[5];
    QAction *m_occurrences[5];
    QAction *m_remove[5];
    QAction *m_removeAll;
    QAction *m_nextHighlight;
    QAction *m_previousHighlight;
};

} // namespace wplus
