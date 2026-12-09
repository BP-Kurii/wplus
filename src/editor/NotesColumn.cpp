#include "NotesColumn.h"

#include "core/Document.h"
#include "core/TextMarks.h"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QLocale>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QToolTip>

#include <algorithm>

namespace wplus {

namespace {

constexpr int kMargin = 6;      // around a box
constexpr int kPadding = 5;     // inside it
constexpr int kGap = 4;         // between boxes
constexpr int kMaxTextLines = 8; // longer notes are cut (the tooltip and editing show all)

} // namespace

NotesColumn::NotesColumn(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("notesColumn"));
    setMouseTracking(true);
    setAttribute(Qt::WA_OpaquePaintEvent);
}

void NotesColumn::setDocument(Document *document)
{
    if (m_document == document)
        return;
    if (m_document)
        disconnect(m_document->marks(), nullptr, this, nullptr);
    m_document = document;
    if (m_document) {
        connect(m_document->marks(), &TextMarks::notesChanged, this, [this] {
            if (!m_editing.isEmpty() && !m_document->marks()->note(m_editing))
                finishEditing(false); // removed meanwhile
            layoutBoxes();
            update();
        });
        connect(m_document->marks(), &TextMarks::notesStatusChanged, this, [this] {
            layoutBoxes();
            update();
        });
    }
    layoutBoxes();
    update();
}

void NotesColumn::setTheme(const EditorTheme &theme)
{
    m_theme = theme;
    update();
}

void NotesColumn::setLines(std::vector<Line> lines)
{
    m_lines = std::move(lines);
    layoutBoxes();
    placeEditor();
    update();
}

int NotesColumn::lineY(qint64 offset) const
{
    // The lines are in order: the last one that starts at or before the offset, if it holds it
    // (the very last line also holds the end of the text).
    const auto it = std::upper_bound(m_lines.begin(), m_lines.end(), offset,
                                     [](qint64 value, const Line &line) { return value < line.start; });
    if (it == m_lines.begin())
        return -1;
    const Line &line = *std::prev(it);
    const bool last = it == m_lines.end();
    return offset < line.next || (last && offset == line.next) ? line.y : -1;
}

void NotesColumn::layoutBoxes()
{
    m_boxes.clear();
    if (!m_document || m_lines.empty())
        return;
    const qint64 first = m_lines.front().start;
    const qint64 last = m_lines.back().next;
    const QFontMetrics metrics(font());
    const int width = std::max(40, this->width() - 2 * kMargin);
    int bottom = statusHeight();
    for (const TextNote &note : m_document->marks()->notes()) {
        if (note.start < first || note.start > last)
            continue;
        const int y = lineY(note.start);
        if (y < 0)
            continue;
        const QRect textArea(0, 0, width - 2 * kPadding, metrics.lineSpacing() * kMaxTextLines);
        const QString text = note.text.isEmpty() ? QStringLiteral(" ") : note.text;
        const int textHeight = std::min(textArea.height(), metrics.boundingRect(textArea, Qt::TextWordWrap, text).height());
        int height = kPadding + metrics.lineSpacing() + 2 + textHeight + kPadding;
        if (note.id == m_editing)
            height = std::max(height, kPadding + metrics.lineSpacing() + 2 + metrics.lineSpacing() * 5 + kPadding);
        const int top = std::max(y, bottom + kGap);
        m_boxes.push_back({note.id, QRect(kMargin, top, width, height), y});
        bottom = top + height;
    }
}

QString NotesColumn::headerOf(const QString &id) const
{
    const TextNote *note = m_document ? m_document->marks()->note(id) : nullptr;
    if (!note)
        return {};
    QString header = note->author.isEmpty() ? tr("Unknown") : note->author;
    if (note->modified.isValid())
        header += QStringLiteral(" · ") + QLocale().toString(note->modified.toLocalTime(), QLocale::ShortFormat);
    return header;
}

void NotesColumn::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.fillRect(rect(), m_theme.notesColumn);
    QColor border = m_theme.text;
    border.setAlpha(40);
    painter.setPen(border);
    painter.drawLine(0, 0, 0, height());
    if (!m_document)
        return;
    const QFontMetrics metrics(font());
    // The status line on top (whether the file changed since the notes were written).
    if (const int status = statusHeight(); status > 0) {
        const bool warning = m_document->marks()->notesStatusIsWarning();
        QColor band = warning ? m_theme.warning : m_theme.note;
        band.setAlpha(40);
        painter.fillRect(QRect(1, 0, width() - 1, status), band);
        painter.setPen(warning ? m_theme.warning : m_theme.text);
        const QRect text(kMargin, 0, width() - 2 * kMargin, status);
        painter.drawText(text, Qt::AlignLeft | Qt::AlignVCenter,
                         metrics.elidedText(m_document->marks()->notesStatus(), Qt::ElideRight, text.width()));
    }
    painter.setRenderHint(QPainter::Antialiasing);
    for (const Box &box : m_boxes) {
        const TextNote *note = m_document->marks()->note(box.id);
        if (!note)
            continue;
        const bool current = box.id == m_current || box.id == m_editing;
        // A line from the noted line to the box.
        QColor link = m_theme.note;
        link.setAlpha(current ? 200 : 110);
        painter.setPen(QPen(link, 1, current ? Qt::SolidLine : Qt::DashLine));
        const int anchorY = box.anchorY + metrics.height() / 2 + 2;
        painter.drawLine(QPointF(0, anchorY), QPointF(box.rect.left(), box.rect.top() + metrics.height() / 2 + kPadding));
        // The box.
        painter.setPen(QPen(current ? m_theme.note : border, current ? 1.5 : 1));
        painter.setBrush(m_theme.noteBox);
        painter.drawRoundedRect(QRectF(box.rect).adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
        painter.fillRect(QRect(box.rect.left() + 1, box.rect.top() + 3, 3, box.rect.height() - 6), m_theme.note);
        // Author and date; where it was found again.
        QString header = headerOf(box.id);
        if (note->place == TextNote::Place::Found)
            header.prepend(QStringLiteral("↻ "));
        else if (note->place == TextNote::Place::Lost)
            header.prepend(QStringLiteral("⚠ "));
        QFont bold = font();
        bold.setBold(true);
        painter.setFont(bold);
        QColor muted = m_theme.text;
        muted.setAlpha(170);
        painter.setPen(note->place == TextNote::Place::Lost ? m_theme.warning : muted);
        const QRect headerRect(box.rect.left() + kPadding + 3, box.rect.top() + kPadding, box.rect.width() - 2 * kPadding - 3,
                               metrics.lineSpacing());
        painter.drawText(headerRect, Qt::AlignLeft | Qt::AlignVCenter,
                         QFontMetrics(bold).elidedText(header, Qt::ElideRight, headerRect.width()));
        painter.setFont(font());
        if (box.id == m_editing)
            continue; // the editor lies over it
        painter.setPen(m_theme.text);
        const QRect textRect(headerRect.left(), headerRect.bottom() + 3, headerRect.width(),
                             box.rect.bottom() - kPadding - headerRect.bottom() - 2);
        painter.save();
        painter.setClipRect(textRect);
        painter.drawText(textRect, Qt::TextWordWrap | Qt::AlignLeft | Qt::AlignTop, note->text);
        painter.restore();
    }
}

int NotesColumn::statusHeight() const
{
    return m_document && !m_document->marks()->notesStatus().isEmpty() ? QFontMetrics(font()).lineSpacing() + 6 : 0;
}

QString NotesColumn::noteAt(const QPoint &position) const
{
    for (const Box &box : m_boxes)
        if (box.rect.contains(position))
            return box.id;
    return {};
}

QRect NotesColumn::boxOf(const QString &id) const
{
    for (const Box &box : m_boxes)
        if (box.id == id)
            return box.rect;
    return {};
}

QString NotesColumn::noteAtOffset(qint64 offset) const
{
    if (!m_document)
        return {};
    for (const TextNote &note : m_document->marks()->notes())
        if (offset >= note.start && (offset < note.end || offset == note.start))
            return note.id;
    return {};
}

void NotesColumn::setCurrentNote(const QString &id)
{
    if (m_current == id)
        return;
    m_current = id;
    update();
}

void NotesColumn::mousePressEvent(QMouseEvent *event)
{
    const QString id = noteAt(event->position().toPoint());
    if (id.isEmpty() || !m_document)
        return QWidget::mousePressEvent(event);
    setCurrentNote(id);
    if (const TextNote *note = m_document->marks()->note(id); note && event->button() == Qt::LeftButton)
        emit noteActivated(note->start, note->end);
}

void NotesColumn::mouseDoubleClickEvent(QMouseEvent *event)
{
    const QString id = noteAt(event->position().toPoint());
    if (!id.isEmpty())
        editNote(id);
}

void NotesColumn::contextMenuEvent(QContextMenuEvent *event)
{
    const QString id = noteAt(event->pos());
    const TextNote *note = id.isEmpty() || !m_document ? nullptr : m_document->marks()->note(id);
    if (!note)
        return;
    setCurrentNote(id);
    QMenu menu(this);
    QAction *edit = menu.addAction(tr("&Edit Note"));
    edit->setObjectName(QStringLiteral("notesColumnEdit"));
    connect(edit, &QAction::triggered, this, [this, id] { editNote(id); });
    QAction *copy = menu.addAction(tr("&Copy Text"));
    connect(copy, &QAction::triggered, this, [text = note->text] { QApplication::clipboard()->setText(text); });
    menu.addSeparator();
    QAction *remove = menu.addAction(tr("&Delete Note"));
    remove->setObjectName(QStringLiteral("notesColumnDelete"));
    connect(remove, &QAction::triggered, this, [this, id] {
        if (m_document)
            m_document->marks()->removeNote(id);
    });
    menu.exec(event->globalPos());
}

bool NotesColumn::event(QEvent *event)
{
    if (event->type() == QEvent::ToolTip) {
        auto *help = static_cast<QHelpEvent *>(event);
        const QString id = noteAt(help->pos());
        const TextNote *note = id.isEmpty() || !m_document ? nullptr : m_document->marks()->note(id);
        if (!note && m_document && help->pos().y() < statusHeight()) {
            QToolTip::showText(help->globalPos(), m_document->marks()->notesStatus(), this);
            return true;
        }
        if (!note) {
            QToolTip::hideText();
            return true;
        }
        QString tip = headerOf(id);
        if (note->created.isValid() && note->created != note->modified)
            tip += QLatin1Char('\n') + tr("Written: %1").arg(QLocale().toString(note->created.toLocalTime(), QLocale::ShortFormat));
        if (note->place == TextNote::Place::Found)
            tip += QLatin1Char('\n') + tr("The file has changed: the note was found again by its text.");
        else if (note->place == TextNote::Place::Lost)
            tip += QLatin1Char('\n') + tr("The file has changed and the noted text was not found: shown at its old line and column.");
        tip += QStringLiteral("\n\n") + note->text;
        QToolTip::showText(help->globalPos(), tip, this);
        return true;
    }
    return QWidget::event(event);
}

// ---------------------------------------------------------------- editing

QString NotesColumn::addNote(qint64 start, qint64 end, const QString &author)
{
    if (!m_document)
        return {};
    finishEditing(true);
    TextNote note;
    note.start = std::min(start, end);
    note.end = std::max(start, end);
    note.author = author;
    const QString id = m_document->marks()->addNote(note);
    m_editingNew = true;
    editNote(id);
    return id;
}

void NotesColumn::editNote(const QString &id)
{
    const TextNote *note = m_document ? m_document->marks()->note(id) : nullptr;
    if (!note)
        return;
    if (m_editing != id) {
        const bool isNew = m_editingNew;
        finishEditing(true);
        m_editingNew = isNew;
    }
    m_editing = id;
    m_current = id;
    m_editingBefore = note->text;
    if (!m_editor) {
        m_editor = new QPlainTextEdit(this);
        m_editor->setObjectName(QStringLiteral("noteEditor"));
        m_editor->setFrameShape(QFrame::NoFrame);
        m_editor->setTabChangesFocus(true);
        m_editor->setPlaceholderText(tr("Your note (Ctrl+Enter keeps it, Escape cancels)"));
        m_editor->installEventFilter(this);
    }
    m_editor->setPlainText(note->text);
    m_editor->moveCursor(QTextCursor::End);
    layoutBoxes();
    placeEditor();
    m_editor->show();
    m_editor->setFocus();
    update();
    emit editingChanged(true);
}

void NotesColumn::placeEditor()
{
    if (!m_editor)
        return;
    QRect box = boxOf(m_editing);
    if (box.isEmpty()) // its line scrolled away: stay where it was
        return;
    const QFontMetrics metrics(font());
    const QRect area(box.left() + kPadding + 3, box.top() + kPadding + metrics.lineSpacing() + 2,
                     box.width() - 2 * kPadding - 3, box.bottom() - kPadding - (box.top() + kPadding + metrics.lineSpacing() + 2));
    m_editor->setGeometry(area);
}

void NotesColumn::finishEditing(bool keep)
{
    if (m_editing.isEmpty())
        return;
    const QString id = m_editing;
    const QString text = m_editor ? m_editor->toPlainText().trimmed() : m_editingBefore;
    const bool wasNew = m_editingNew;
    m_editing.clear();
    m_editingNew = false;
    if (m_editor) {
        QPlainTextEdit *editor = m_editor;
        m_editor = nullptr;
        editor->removeEventFilter(this);
        editor->hide();
        editor->deleteLater();
    }
    if (m_document) {
        TextMarks *marks = m_document->marks();
        if (!keep) {
            if (wasNew)
                marks->removeNote(id);
        } else if (text.isEmpty()) {
            marks->removeNote(id); // an empty note is none
        } else {
            marks->setNoteText(id, text);
        }
    }
    layoutBoxes();
    update();
    emit editingChanged(false);
}

bool NotesColumn::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_editor) {
        if (event->type() == QEvent::KeyPress) {
            auto *key = static_cast<QKeyEvent *>(event);
            if (key->key() == Qt::Key_Escape) {
                finishEditing(false);
                return true;
            }
            if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) && (key->modifiers() & Qt::ControlModifier)) {
                finishEditing(true);
                return true;
            }
        } else if (event->type() == QEvent::FocusOut) {
            auto *focus = static_cast<QFocusEvent *>(event);
            if (focus->reason() != Qt::PopupFocusReason) // the editor's own context menu
                QMetaObject::invokeMethod(this, [this] { finishEditing(true); }, Qt::QueuedConnection);
        }
    }
    return QWidget::eventFilter(watched, event);
}

} // namespace wplus
