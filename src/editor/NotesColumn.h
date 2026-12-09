#pragma once

#include "editor/EditorTheme.h"
#include "editor/wplus_editor_export.h"

#include <QWidget>

#include <vector>

class QPlainTextEdit;

namespace wplus {

class Document;

// The notes column: the notes of the lines on screen, like the comments beside a page
// in Word, right of the minimap of a text or hex view. The view tells it after each paint where
// its lines are (`setLines`); the notes themselves live in the document (TextMarks). A box shows
// the author, the date and the text; a click selects the noted text, a double-click edits it.
class WPLUS_EDITOR_EXPORT NotesColumn : public QWidget
{
    Q_OBJECT

public:
    // A line of the view as painted: its bytes [start, next) and where it is (column coordinates).
    struct Line
    {
        qint64 start = 0;
        qint64 next = 0;
        int y = 0;
        int height = 0;
    };

    explicit NotesColumn(QWidget *parent = nullptr);

    void setDocument(Document *document);
    void setTheme(const EditorTheme &theme);
    void setLines(std::vector<Line> lines);

    // A new note on [start, end) by `author`, opened for typing; returns its id.
    QString addNote(qint64 start, qint64 end, const QString &author);
    void editNote(const QString &id);
    bool isEditing() const { return m_editor != nullptr; }
    QString editingNote() const { return m_editing; }
    // Ends typing: keeps the text (an empty note is removed) or drops the change.
    void finishEditing(bool keep);
    QPlainTextEdit *editor() const { return m_editor; }

    QString currentNote() const { return m_current; }
    void setCurrentNote(const QString &id);
    QString noteAt(const QPoint &position) const;
    QRect boxOf(const QString &id) const; // empty when it is not shown
    // The note at `offset` (its range contains it or it starts there), else empty.
    QString noteAtOffset(qint64 offset) const;

signals:
    void noteActivated(qint64 start, qint64 end); // clicked: the view selects the noted text
    void editingChanged(bool editing);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    bool event(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    struct Box
    {
        QString id;
        QRect rect;
        int anchorY = 0; // the y of its line
    };
    void layoutBoxes();
    int lineY(qint64 offset) const; // -1: not on screen
    QString headerOf(const QString &id) const;
    int statusHeight() const;
    void placeEditor();

    Document *m_document = nullptr;
    EditorTheme m_theme;
    std::vector<Line> m_lines;
    std::vector<Box> m_boxes;
    QString m_current;
    QString m_editing;
    QString m_editingBefore; // the text before typing (Escape restores it)
    bool m_editingNew = false;
    QPlainTextEdit *m_editor = nullptr; // while typing
};

} // namespace wplus
