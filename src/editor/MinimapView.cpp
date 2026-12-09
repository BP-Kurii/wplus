#include "MinimapView.h"

#include "EditorView.h"
#include "DiffDecorations.h"
#include "OccurrenceCounter.h"
#include "core/TextMarks.h"

#include <QCoreApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>

#include <algorithm>

namespace wplus {

MinimapView::MinimapView(EditorView *editor)
    : QWidget(editor)
    , m_editor(editor)
{
    setCursor(Qt::ArrowCursor);
    setAttribute(Qt::WA_OpaquePaintEvent);
}

qint64 MinimapView::firstLine() const
{
    const qint64 total = m_editor->document()->lineCount();
    const qint64 rows = std::max(1, height() / kLineHeight);
    if (total <= rows)
        return 0;
    // Scroll proportionally: top of the editor -> top of the minimap, bottom -> bottom.
    const qint64 maxFirst = total - rows;
    const qint64 editorRange = std::max<qint64>(1, total - m_editor->visibleLineCount());
    const double ratio = std::clamp(double(m_editor->firstVisibleLine()) / double(editorRange), 0.0, 1.0);
    return std::clamp<qint64>(qint64(ratio * double(maxFirst) + 0.5), 0, maxFirst);
}

qint64 MinimapView::lineAt(int y) const
{
    return std::clamp<qint64>(firstLine() + std::max(0, y) / kLineHeight, 0, m_editor->document()->lineCount() - 1);
}

void MinimapView::invalidate()
{
    m_cacheValid = false;
    update();
}

void MinimapView::renderCache(qint64 first)
{
    const qreal ratio = devicePixelRatioF();
    m_cache = QImage(size() * ratio, QImage::Format_ARGB32_Premultiplied);
    m_cache.setDevicePixelRatio(ratio);
    const EditorTheme &theme = m_editor->theme();
    m_cache.fill(theme.background);

    QPainter painter(&m_cache);
    const Document *document = m_editor->document();
    const int rows = height() / kLineHeight + 1;
    const std::vector<qint64> starts = document->lineStarts(first, rows + 1);
    const int tabWidth = m_editor->tabWidth();
    const int maxColumns = std::max(1, width() - 6);
    const bool utf8 = document->textEncoding() == Encoding::Utf8;
    QColor ink = theme.text;
    ink.setAlpha(110);
    // Large-file mode: only the marks, no text.
    const bool text = !(m_editor->isLargeFile() && m_editor->settings().largeFile.noMinimapText);

    for (int i = 0; i < rows && size_t(i) < starts.size() && first + i < document->lineCount(); ++i) {
        const int y = i * kLineHeight;
        if (const DiffDecorations *diff = m_editor->diff()) { // compare mode: the differences
            const auto state = diff->stateOf(first + i);
            if (state != DiffDecorations::LineState::Equal)
                painter.fillRect(QRect(0, y, 4, kLineHeight),
                                 theme.diffBar(state == DiffDecorations::LineState::Changed, diff->isLeft()));
        } else {
            bool deletedAbove = false;
            if (const QColor color = m_editor->changeBarColor(first + i, &deletedAbove); color.isValid())
                painter.fillRect(QRect(0, y, 2, kLineHeight), color);
            if (deletedAbove)
                painter.fillRect(QRect(0, y - 1, 3, 2), theme.versionDeleted);
        }

        const qint64 start = starts[size_t(i)];
        const qint64 end = size_t(i) + 1 < starts.size() ? starts[size_t(i) + 1] : document->size();
        // Highlights and bookmarks at the right edge.
        const TextMarks *marks = document->marks();
        if (const auto highlights = marks->highlightsIn(start, std::max(end, start + 1)); !highlights.empty())
            painter.fillRect(QRect(width() - 8, y, 4, kLineHeight),
                             theme.highlight[size_t(highlights.front().style) % theme.highlight.size()].darker(115));
        if (const auto markers = marks->markersIn(start, std::max(end, start + 1)); !markers.empty())
            painter.fillRect(QRect(width() - 8, y, 4, kLineHeight), QColor::fromRgba(markers.front()->color).darker(115));
        if (marks->hasBookmark(start))
            painter.fillRect(QRect(width() - 4, y - 1, 4, kLineHeight + 2), theme.bookmark);
        if (!text)
            continue;
        // UTF-8 has at most 4 bytes per column; nothing beyond maxColumns is drawn.
        const QByteArray bytes = document->read(start, std::min<qint64>(end - start, qint64(maxColumns) * 4));
        int column = 0;
        int runStart = -1;
        auto flush = [&] {
            if (runStart >= 0)
                painter.fillRect(QRect(4 + runStart, y, column - runStart, kLineHeight - 1), ink);
            runStart = -1;
        };
        for (const char c : bytes) {
            const auto byte = static_cast<unsigned char>(c);
            if (byte == '\n' || byte == '\r' || column >= maxColumns)
                break;
            if (utf8 && (byte & 0xC0) == 0x80) // UTF-8 continuation byte: same column
                continue;
            if (byte == '\t') {
                flush();
                column = (column / tabWidth + 1) * tabWidth;
            } else if (byte == ' ') {
                flush();
                ++column;
            } else {
                if (runStart < 0)
                    runStart = column;
                ++column;
            }
        }
        flush();
    }
    m_cacheFirst = first;
    m_cacheValid = true;
}

void MinimapView::paintEvent(QPaintEvent *)
{
    const qint64 first = firstLine();
    if (!m_cacheValid || first != m_cacheFirst || m_cache.deviceIndependentSize().toSize() != size())
        renderCache(first);

    QPainter painter(this);
    painter.drawImage(0, 0, m_cache);

    // The part of the document that is visible in the editor.
    const int top = int(m_editor->firstVisibleLine() - first) * kLineHeight;
    const int visibleHeight = std::max(6, int(m_editor->visibleLineCount()) * kLineHeight);
    painter.fillRect(QRect(0, top, width(), visibleHeight), QColor(0, 0, 0, 22));
    painter.setPen(QColor(0, 0, 0, 60));
    painter.drawRect(QRect(0, top, width() - 1, visibleHeight - 1));

    // Lines with occurrences of the selected text, at the right edge.
    const std::vector<qint64> &lines = m_editor->occurrences()->result().lines;
    if (!lines.empty()) {
        const QColor mark = m_editor->theme().occurrence.darker(170);
        const qint64 last = first + height() / kLineHeight;
        for (auto line = std::lower_bound(lines.begin(), lines.end(), first); line != lines.end() && *line <= last; ++line)
            painter.fillRect(QRect(width() - 6, int(*line - first) * kLineHeight, 6, std::max(2, kLineHeight)), mark);
    }

    painter.setPen(m_editor->theme().pageGuide);
    painter.drawLine(0, 0, 0, height());
}

void MinimapView::scrollEditorTo(int y)
{
    // Center the editor on the clicked line.
    m_editor->scrollToLine(lineAt(y) - m_editor->visibleLineCount() / 2);
}

void MinimapView::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton)
        scrollEditorTo(int(event->position().y()));
}

void MinimapView::mouseMoveEvent(QMouseEvent *event)
{
    if (event->buttons() & Qt::LeftButton)
        scrollEditorTo(int(event->position().y()));
}

void MinimapView::wheelEvent(QWheelEvent *event)
{
    QCoreApplication::sendEvent(m_editor->verticalScrollBar(), event);
}

} // namespace wplus
