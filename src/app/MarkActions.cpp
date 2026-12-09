#include "MarkActions.h"

#include "core/ByteInspector.h"
#include "core/Document.h"
#include "core/LineDecoder.h"
#include "core/SearchPattern.h"
#include "core/TextMarks.h"
#include "core/TextSearch.h"
#include "editor/EditorView.h"

#include <QAction>
#include <QClipboard>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QLocale>
#include <QMenu>
#include <QPainter>
#include <QPointer>
#include <QThreadPool>
#include <QWidget>

#include <atomic>
#include <memory>

namespace wplus {

namespace {

const char *const kColorNames[TextMarks::kStyles] = {
    QT_TRANSLATE_NOOP("wplus::MarkActions", "Color &1"), QT_TRANSLATE_NOOP("wplus::MarkActions", "Color &2"),
    QT_TRANSLATE_NOOP("wplus::MarkActions", "Color &3"), QT_TRANSLATE_NOOP("wplus::MarkActions", "Color &4"),
    QT_TRANSLATE_NOOP("wplus::MarkActions", "Color &5")};

bool onlySpaces(const QByteArray &bytes)
{
    for (const char c : bytes) {
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
            return false;
    }
    return true;
}

// The selection, or the word at the caret (also right before the caret).
std::pair<qint64, qint64> targetRange(const EditorView *view, bool *isWord = nullptr)
{
    if (isWord)
        *isWord = false;
    if (view->hasSelection())
        return {view->selectionStart(), view->selectionEnd()};
    const Document *document = view->document();
    for (const qint64 at : {view->caretPosition(), view->caretPosition() - 1}) {
        if (at < 0)
            continue;
        const auto [start, end] = view->wordRangeAt(at);
        if (end > start && end - start <= 4096 && !onlySpaces(document->read(start, end - start))) {
            if (isWord)
                *isWord = true;
            return {start, end};
        }
    }
    return {0, 0};
}

} // namespace

MarkActions::MarkActions(std::function<EditorView *()> currentView, QWidget *parent)
    : QObject(parent)
    , m_currentView(std::move(currentView))
    , m_parent(parent)
    , m_bookmarkMenu(new QMenu(tr("&Bookmarks"), parent))
    , m_highlightMenu(new QMenu(tr("&Highlight"), parent))
{
    m_bookmarkMenu->setObjectName(QStringLiteral("bookmarkMenu"));
    m_highlightMenu->setObjectName(QStringLiteral("highlightMenu"));
    const auto make = [this](const QString &name, const QString &text, const QKeySequence &shortcut, auto slot) {
        auto *action = new QAction(text, m_parent);
        action->setObjectName(name);
        action->setShortcut(shortcut);
        connect(action, &QAction::triggered, this, slot);
        return action;
    };

    m_toggle = make(QStringLiteral("toggleBookmark"), tr("&Toggle Bookmark"), QKeySequence(Qt::CTRL | Qt::Key_F2),
                    &MarkActions::toggleBookmark);
    m_next = make(QStringLiteral("nextBookmark"), tr("&Next Bookmark"), QKeySequence(Qt::Key_F2), [this] { gotoBookmark(true); });
    m_previous = make(QStringLiteral("previousBookmark"), tr("&Previous Bookmark"), QKeySequence(Qt::SHIFT | Qt::Key_F2),
                      [this] { gotoBookmark(false); });
    m_clear = make(QStringLiteral("clearBookmarks"), tr("&Clear All Bookmarks"), {}, &MarkActions::clearBookmarks);
    m_cutLines = make(QStringLiteral("cutBookmarkedLines"), tr("C&ut Bookmarked Lines"), {}, &MarkActions::cutBookmarkedLines);
    m_copyLines = make(QStringLiteral("copyBookmarkedLines"), tr("C&opy Bookmarked Lines"), {}, &MarkActions::copyBookmarkedLines);
    m_deleteLines = make(QStringLiteral("deleteBookmarkedLines"), tr("&Delete Bookmarked Lines"), {},
                         &MarkActions::deleteBookmarkedLines);
    m_deleteUnmarked = make(QStringLiteral("deleteUnmarkedLines"), tr("Delete Lines &Without Bookmark"), {},
                            &MarkActions::deleteUnmarkedLines);
    m_invert = make(QStringLiteral("invertBookmarks"), tr("&Invert Bookmarks"), {}, &MarkActions::invertBookmarks);

    for (int style = 0; style < TextMarks::kStyles; ++style) {
        const QString color = tr(kColorNames[style]);
        m_highlight[style] = make(QStringLiteral("highlight:%1").arg(style), color,
                                  QKeySequence(Qt::ALT | Qt::Key(Qt::Key_1 + style)), [this, style] { highlightSelection(style); });
        m_occurrences[style] = make(QStringLiteral("highlightAll:%1").arg(style), color, {},
                                    [this, style] { highlightAllOccurrences(style); });
        m_remove[style] = make(QStringLiteral("removeHighlight:%1").arg(style), color, {}, [this, style] { removeHighlights(style); });
        for (QAction *action : {m_highlight[style], m_occurrences[style], m_remove[style]})
            action->setIcon(swatch(style));
    }
    m_removeAll = make(QStringLiteral("removeAllHighlights"), tr("&All Colors"), {}, // Alt+0 is "Fold All"
                       [this] { removeHighlights(-1); });
    m_nextHighlight = make(QStringLiteral("nextHighlight"), tr("Go to &Next Highlight"), {}, [this] { gotoHighlight(true); });
    m_previousHighlight = make(QStringLiteral("previousHighlight"), tr("Go to &Previous Highlight"), {},
                               [this] { gotoHighlight(false); });

    m_bookmarkMenu->addActions({m_toggle, m_next, m_previous, m_clear});
    m_bookmarkMenu->addSeparator();
    m_bookmarkMenu->addActions({m_cutLines, m_copyLines, m_deleteLines, m_deleteUnmarked, m_invert});
    fillHighlightMenu();
    connect(m_bookmarkMenu, &QMenu::aboutToShow, this, &MarkActions::fillBookmarkMenu);
    // Greyed out only while the menu is open: the shortcuts always work (each command
    // checks itself whether it can do something).
    connect(m_bookmarkMenu, &QMenu::aboutToHide, this, [this] {
        for (QAction *action : {m_toggle, m_next, m_previous, m_clear, m_cutLines, m_copyLines, m_deleteLines,
                                m_deleteUnmarked, m_invert})
            action->setEnabled(true);
    });
}

QIcon MarkActions::swatch(int style) const
{
    const EditorTheme theme;
    QPixmap pixmap(16, 16);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    const QColor color = theme.highlight[size_t(style)];
    painter.setPen(color.darker(140));
    painter.setBrush(color);
    painter.drawRoundedRect(QRectF(1.5, 3.5, 13, 9), 2, 2);
    return QIcon(pixmap);
}

void MarkActions::fillBookmarkMenu()
{
    m_bookmarkMenu->clear();
    m_bookmarkMenu->addActions({m_toggle, m_next, m_previous, m_clear});
    m_bookmarkMenu->addSeparator();
    m_bookmarkMenu->addActions({m_cutLines, m_copyLines, m_deleteLines, m_deleteUnmarked, m_invert});
    EditorView *view = m_currentView();
    const bool any = view && !view->document()->marks()->bookmarks().empty();
    const bool editable = view && !view->document()->isReadOnly();
    for (QAction *action : {m_next, m_previous, m_clear, m_copyLines})
        action->setEnabled(any);
    for (QAction *action : {m_cutLines, m_deleteLines, m_deleteUnmarked})
        action->setEnabled(any && editable);
    m_invert->setEnabled(view != nullptr && !view->document()->isIndexing());
    m_toggle->setEnabled(view != nullptr);
    if (!any)
        return;
    // The bookmarks with the start of their line.
    m_bookmarkMenu->addSeparator();
    const Document *document = view->document();
    const std::vector<qint64> &bookmarks = document->marks()->bookmarks();
    int listed = 0;
    for (const qint64 start : bookmarks) {
        if (listed++ == kListedBookmarks) {
            QAction *more = m_bookmarkMenu->addAction(tr("%n more bookmarks (F2 goes through them)", nullptr,
                                                         int(bookmarks.size()) - kListedBookmarks));
            more->setEnabled(false);
            break;
        }
        QByteArray bytes = document->read(start, 200);
        if (const qsizetype end = bytes.indexOf('\n'); end >= 0)
            bytes.truncate(end);
        QString text = decodeToString(bytes, document->textEncoding()).simplified();
        if (text.size() > 60)
            text = text.left(60) + QStringLiteral("…");
        const qint64 line = document->lineOfOffset(start);
        const QString where = line >= 0 ? tr("Line %1").arg(QLocale().toString(line + 1))
                                        : tr("Offset %1").arg(QLocale().toString(start));
        text.replace(QLatin1Char('&'), QStringLiteral("&&"));
        QAction *action = m_bookmarkMenu->addAction(QStringLiteral("%1: %2").arg(where, text));
        connect(action, &QAction::triggered, this, [this, start] {
            if (EditorView *current = m_currentView()) {
                current->setSelection(start, start);
                current->setFocus();
            }
        });
    }
}

void MarkActions::fillHighlightMenu()
{
    QMenu *selection = m_highlightMenu->addMenu(tr("Highlight &Selection"));
    QMenu *all = m_highlightMenu->addMenu(tr("Highlight All &Occurrences"));
    QMenu *remove = m_highlightMenu->addMenu(tr("&Remove Highlighting"));
    for (int style = 0; style < TextMarks::kStyles; ++style) {
        selection->addAction(m_highlight[style]);
        all->addAction(m_occurrences[style]);
        remove->addAction(m_remove[style]);
    }
    remove->addSeparator();
    remove->addAction(m_removeAll);
    m_highlightMenu->addSeparator();
    m_highlightMenu->addActions({m_nextHighlight, m_previousHighlight});
}

// ---------------------------------------------------------------- bookmarks

void MarkActions::toggleBookmark()
{
    if (EditorView *view = m_currentView())
        view->document()->marks()->toggleBookmark(view->caretPosition());
}

void MarkActions::gotoBookmark(bool forward)
{
    EditorView *view = m_currentView();
    if (!view)
        return;
    const qint64 target = view->document()->marks()->nextBookmark(view->caretPosition(), forward);
    if (target < 0) {
        emit message(tr("There are no bookmarks."));
        return;
    }
    view->setSelection(target, target);
}

void MarkActions::clearBookmarks()
{
    if (EditorView *view = m_currentView())
        view->document()->marks()->clearBookmarks();
}

QByteArray MarkActions::bookmarkedText() const
{
    EditorView *view = m_currentView();
    if (!view)
        return {};
    const Document *document = view->document();
    const QByteArray ending = document->lineEndingBytes();
    QByteArray text;
    for (const auto &[start, next] : document->marks()->bookmarkedLines()) {
        if (text.size() > 64 * 1024 * 1024)
            break; // more than fits sensibly into the clipboard
        QByteArray line = document->read(start, next - start);
        if (!line.endsWith('\n'))
            line += ending;
        text += line;
    }
    return text;
}

void MarkActions::copyBookmarkedLines()
{
    EditorView *view = m_currentView();
    if (!view || view->document()->marks()->bookmarks().empty())
        return;
    QGuiApplication::clipboard()->setText(decodeToString(bookmarkedText(), view->document()->textEncoding()));
}

void MarkActions::removeRanges(EditorView *view, const std::vector<std::pair<qint64, qint64>> &ranges)
{
    Document *document = view->document();
    if (document->isReadOnly()) {
        emit message(tr("The document is read-only."));
        return;
    }
    document->breakUndoGroup();
    document->beginCompoundEdit();
    for (auto it = ranges.rbegin(); it != ranges.rend(); ++it) {
        if (it->second > it->first)
            document->remove(it->first, it->second - it->first);
    }
    document->endCompoundEdit();
    document->breakUndoGroup();
}

void MarkActions::cutBookmarkedLines()
{
    EditorView *view = m_currentView();
    if (!view || view->document()->marks()->bookmarks().empty() || view->document()->isReadOnly())
        return;
    copyBookmarkedLines();
    deleteBookmarkedLines();
}

void MarkActions::deleteBookmarkedLines()
{
    EditorView *view = m_currentView();
    if (!view || view->document()->marks()->bookmarks().empty())
        return;
    if (view->document()->isReadOnly()) {
        emit message(tr("The document is read-only."));
        return;
    }
    // The bookmarks go with their lines (otherwise they would move to the neighbors).
    const auto lines = view->document()->marks()->bookmarkedLines();
    view->document()->marks()->clearBookmarks();
    removeRanges(view, lines);
}

void MarkActions::deleteUnmarkedLines()
{
    EditorView *view = m_currentView();
    if (!view)
        return;
    const Document *document = view->document();
    const auto lines = document->marks()->bookmarkedLines();
    if (lines.empty()) {
        emit message(tr("There are no bookmarks: no line would be left."));
        return;
    }
    std::vector<std::pair<qint64, qint64>> gaps;
    qint64 previous = 0;
    for (const auto &[start, next] : lines) {
        if (start > previous)
            gaps.emplace_back(previous, start);
        previous = next;
    }
    if (previous < document->size())
        gaps.emplace_back(previous, document->size());
    removeRanges(view, gaps);
}

void MarkActions::invertBookmarks()
{
    EditorView *view = m_currentView();
    if (!view)
        return;
    const Document *document = view->document();
    if (document->isIndexing()) {
        emit message(tr("The file is still being indexed."));
        return;
    }
    const qint64 count = document->lineCount();
    if (count > kMaxInvertLines) {
        emit message(tr("The document has too many lines to invert the bookmarks."));
        return;
    }
    TextMarks *marks = document->marks();
    std::vector<qint64> inverted;
    for (const qint64 start : document->lineStarts(0, count)) {
        if (start == document->size() && start > 0)
            continue; // the empty line after the last line break
        if (!marks->hasBookmark(start))
            inverted.push_back(start);
    }
    marks->setBookmarks(inverted);
}

// ---------------------------------------------------------------- highlights

void MarkActions::highlightSelection(int style)
{
    EditorView *view = m_currentView();
    if (!view)
        return;
    const auto [start, end] = targetRange(view);
    if (end > start)
        view->document()->marks()->addHighlight(start, end, style);
}

void MarkActions::highlightAllOccurrences(int style, const std::function<void(int)> &done)
{
    EditorView *view = m_currentView();
    if (!view)
        return;
    bool word = false;
    const auto [start, end] = targetRange(view, &word);
    if (end <= start)
        return;
    Document *document = view->document();
    const QByteArray needle = document->read(start, end - start);
    SearchQuery query;
    query.matchCase = true;
    if (word) { // a word at the caret: only whole words
        query.pattern = decodeToString(needle, document->textEncoding());
        query.wholeWord = true;
    } else { // exactly the selected bytes
        query.mode = SearchQuery::Mode::Hex;
        query.pattern = hexString(needle);
    }
    const auto pattern = SearchPattern::compile(query, nullptr, document->textEncoding());
    if (!pattern)
        return;

    // Searched on a snapshot in the background; dropped if the text changes meanwhile.
    auto stale = std::make_shared<std::atomic_bool>(false);
    const QMetaObject::Connection watch =
        connect(document, &Document::textEdited, this, [stale] { stale->store(true); });
    QPointer<MarkActions> self(this);
    QPointer<Document> target(document);
    QThreadPool::globalInstance()->start([self, target, stale, watch, style, done, pattern = *pattern,
                                          text = document->snapshot()] {
        auto ranges = std::make_shared<std::vector<std::pair<qint64, qint64>>>();
        TextSearch::forEachMatch(text, pattern, 0, text.size(), [&](const SearchMatch &match) {
            ranges->emplace_back(match.offset, match.offset + match.length);
            return int(ranges->size()) < kMaxOccurrences;
        });
        QMetaObject::invokeMethod(qApp, [self, target, stale, watch, style, done, ranges] {
            QObject::disconnect(watch);
            if (!self || !target)
                return;
            if (stale->load()) {
                emit self->message(tr("The text changed during the search; nothing was highlighted."));
                return;
            }
            target->marks()->addHighlights(*ranges, style);
            const int count = int(ranges->size());
            emit self->message(count >= kMaxOccurrences
                                   ? tr("The first %1 occurrences were highlighted.").arg(QLocale().toString(count))
                                   : tr("%n occurrences highlighted.", nullptr, count));
            if (done)
                done(count);
        });
    });
}

void MarkActions::removeHighlights(int style)
{
    if (EditorView *view = m_currentView())
        view->document()->marks()->removeHighlights(style);
}

void MarkActions::gotoHighlight(bool forward)
{
    EditorView *view = m_currentView();
    if (!view)
        return;
    TextMarks *marks = view->document()->marks();
    const qint64 from = forward ? view->selectionEnd() - (view->hasSelection() ? 1 : 0) : view->selectionStart();
    const qint64 start = marks->nextHighlight(from, forward);
    if (start < 0) {
        emit message(tr("There are no highlights."));
        return;
    }
    qint64 end = start;
    for (const TextHighlight &h : marks->highlightsIn(start, start + 1)) {
        if (h.start == start)
            end = std::max(end, h.end);
    }
    view->setSelection(start, end);
}

} // namespace wplus
