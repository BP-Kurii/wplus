#include "EditorView.h"

#include "CompletionPopup.h"
#include "DisplayFilterSet.h"
#include "BinaryAnalysis.h"
#include "DocumentStructure.h"
#include "JsonSchema.h"
#include "XmlSchema.h"
#include "ColorPicker.h"

#include <wplus/Csv.h>

#include <wplus/ColorLiteral.h>
#include "ImageCache.h"
#include "core/NetworkPath.h"
#include "InlineSuggestionProviders.h"
#include "MinimapView.h"
#include "OccurrenceCounter.h"
#include "DiffDecorations.h"
#include "core/NaturalCompare.h"
#include "core/TextMarks.h"

#include <QClipboard>
#include <QCollator>
#include <QDir>
#include <QFileInfo>
#include <QUrl>
#include <QFontDatabase>
#include <QGuiApplication>
#include "NotesColumn.h"
#include "SpellService.h"
#include "TypingBehavior.h"

#include <QContextMenuEvent>
#include <QDateTime>
#include <QDrag>
#include <QMimeData>
#include <QKeyEvent>
#include <QMenu>
#include <QPainter>
#include <QPointer>
#include <QPainterPath>
#include <QRegularExpression>
#include <QScrollBar>
#include <QStyleHints>
#include <QTimer>
#include <QTextBoundaryFinder>
#include <QTextDocument>
#include <QToolTip>

#include <algorithm>
#include <climits>
#include <cmath>

namespace wplus {

namespace {

constexpr qint64 kMaxClipboardBytes = 256 * 1024 * 1024;
constexpr qint64 kMaxOccurrenceBytes = 800; // about 200 characters

enum CharClass { Word, Space, Other };

CharClass charClass(const DisplayUnit &unit)
{
    if (unit.kind == DisplayUnit::Kind::Tab)
        return Space;
    if (unit.kind != DisplayUnit::Kind::Text)
        return Other;
    if (unit.codePoint == U'_' || QChar::isLetterOrNumber(unit.codePoint))
        return Word;
    return QChar::isSpace(unit.codePoint) ? Space : Other;
}

void appendCodePoint(QString &text, char32_t codePoint)
{
    if (QChar::requiresSurrogates(codePoint)) {
        text.append(QChar(QChar::highSurrogate(codePoint)));
        text.append(QChar(QChar::lowSurrogate(codePoint)));
    } else {
        text.append(QChar(char16_t(codePoint)));
    }
}

QFont baseFontFor(const EditorSettings &settings)
{
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (settings.fontFamily.isEmpty()) {
        font.setFamilies({QStringLiteral("Cascadia Mono"), QStringLiteral("Consolas"),
                          QStringLiteral("DejaVu Sans Mono"), QStringLiteral("Liberation Mono"), font.family()});
    } else {
        font.setFamilies({settings.fontFamily});
    }
    font.setPointSizeF(settings.fontPointSize);
    return font;
}

} // namespace

// ---------------------------------------------------------------- LineLayout

int EditorView::LineLayout::rowOfUnit(int unit) const
{
    return int(std::upper_bound(rowStarts.begin(), rowStarts.end(), unit) - rowStarts.begin()) - 1;
}

qreal EditorView::LineLayout::rowWidth(int row) const
{
    const int end = rowEnd(row);
    if (end <= rowBegin(row))
        return 0;
    return x[size_t(end) - 1] + advance[size_t(end) - 1];
}

// ---------------------------------------------------------------- construction

EditorView::EditorView(Document *document, QWidget *parent)
    : QAbstractScrollArea(parent)
    , m_document(document)
    , m_minimap(new MinimapView(this))
    , m_notesColumn(new NotesColumn(this))
    , m_structure(new DocumentStructure(document, this))
{
    m_notesColumn->hide();
    m_notesColumn->setDocument(document);
    connect(m_notesColumn, &NotesColumn::noteActivated, this, [this](qint64 start, qint64 end) {
        setSelection(start, end);
        setFocus();
    });
    connect(m_notesColumn, &NotesColumn::editingChanged, this, [this] { updateMinimapGeometry(); });
    connect(m_structure, &DocumentStructure::structureChanged, this, [this] {
        m_blocksMoved = false; // the new tree's blocks hold
        m_movedBlocks.clear();
        m_embeddedMoved = false;
        m_movedEmbedded.clear();
        validateFolds();
        viewport()->update();
        if (m_ghostWanted && !m_structure->isPending()) {
            m_ghostWanted = false;
            if (m_caret == m_ghostOffset)
                computeInlineSuggestion();
        }
        if (m_completionWanted && !m_structure->isPending()) {
            m_completionWanted = false;
            if (m_caret == m_completionCaret)
                computeCompletions(m_completionTyped);
        }
    });
    // Code and quote boxes and tables stay while the text is analysed again after an edit: the
    // last tree's blocks move with the edits until the new tree is there (bug 2026-11-22: the box
    // under the caret's paragraph vanished for a moment on every key, the text below jumped).
    // The pointer of the command line moves with edits before it; an edit inside ends it.
    connect(m_document, &Document::textEdited, this, [this](qint64 position, qint64 removed, qint64 inserted, qint64) {
        if (!m_pointer)
            return;
        if (position + removed <= m_pointer->start) {
            m_pointer->start += inserted - removed;
            m_pointer->end += inserted - removed;
        } else if (position < m_pointer->end || (removed == 0 && position == m_pointer->end && m_pointer->start == m_pointer->end)) {
            m_pointer.reset();
            m_pointerNote = {};
        }
    });
    connect(m_document, &Document::textEdited, this, [this](qint64 position, qint64 removed, qint64 inserted, qint64) {
        if (!m_blocksMoved) {
            const auto tree = m_structure->tree();
            m_movedBlocks = tree ? tree->blocks : std::vector<BlockDecoration>{};
            m_blocksMoved = true;
        }
        const qint64 delta = inserted - removed;
        const auto move = [&](qint64 &start, qint64 &end) {
            if (position + removed <= start) { // before the block (also right at its start)
                start += delta;
                end += delta;
            } else if (position <= end) { // inside it (or a removal reaching into it)
                start = std::min(start, position);
                end = std::max(start, end + delta);
            }
        };
        for (BlockDecoration &block : m_movedBlocks)
            move(block.start, block.end);
        if (!m_embeddedMoved) {
            m_movedEmbedded = m_structure->embedded();
            m_embeddedMoved = true;
        }
        for (EmbeddedRange &part : m_movedEmbedded) {
            // Typing at a part's end stays in it (the next character after "<?php echo $a" ...).
            if (position + removed <= part.start) {
                part.start += delta;
                part.end += delta;
            } else if (position <= part.end) {
                part.start = std::min(part.start, position);
                part.end = std::max(part.start, part.end + delta);
            }
        }
        if (m_heldContainer.start >= 0)
            move(m_heldContainer.start, m_heldContainer.end);
    });
    connect(m_document, &Document::linesEdited, this, [this](qint64 first, qint64 removed, qint64 inserted) {
        // Version marks below the edit move with their lines until they are computed again.
        for (VersionChange &change : m_versionChanges)
            if (change.line > first + removed)
                change.line += inserted - removed;
        if (!m_annotations.empty() && first < qint64(m_annotations.size())) {
            // The edited line and new lines have no annotation until they are computed again.
            m_annotations[size_t(first)] = {};
            const auto at = m_annotations.begin() + qsizetype(first) + 1;
            const qint64 gone = std::min<qint64>(removed, qint64(m_annotations.end() - at));
            m_annotations.erase(at, at + qsizetype(gone));
            m_annotations.insert(m_annotations.begin() + qsizetype(first) + 1, size_t(inserted), LineAnnotation{});
        }
        if (!m_folds.isEmpty())
            changeFolds([&] {
                const auto before = m_folds.folds();
                m_folds.onLinesEdited(first, removed, inserted);
                return before != m_folds.folds();
            });
    });
    connect(m_document, &Document::reset, this, [this] {
        m_movedBlocks.clear(); // reloaded: no block until the new tree
        m_blocksMoved = true;
        m_movedEmbedded.clear();
        m_embeddedMoved = true;
        m_heldContainer = {};
        changeFolds([this] {
            const bool had = !m_folds.isEmpty();
            m_folds.clear();
            return had;
        });
        m_inlineFolds.clear();
        m_topStart = lineStartAt(std::min(m_topStart, m_document->size()));
        m_topRow = 0;
        m_topPixel = 0;
        updateScrollBars();
    });
    // The view keeps showing the same text when lines above it change.
    connect(m_document, &Document::textEdited, this, [this](qint64 position, qint64 removed, qint64 inserted, qint64) {
        if (!m_inlineFolds.empty()) {
            const qint64 delta = inserted - removed;
            bool changed = false;
            for (auto it = m_inlineFolds.begin(); it != m_inlineFolds.end();) {
                if (position + removed <= it->first) { // before the block: it moves
                    it->first += delta;
                    it->second += delta;
                    changed = changed || delta != 0;
                } else if (position > it->second) { // after it
                } else { // inside: open it
                    it = m_inlineFolds.erase(it);
                    changed = true;
                    continue;
                }
                ++it;
            }
            if (changed)
                inlineFoldsChanged();
        }
        if (position >= m_topStart)
            return;
        m_topStart = position + removed <= m_topStart ? m_topStart + inserted - removed : position;
        m_topStart = lineStartAt(m_topStart);
    });
    setAttribute(Qt::WA_InputMethodEnabled);
    setFocusPolicy(Qt::StrongFocus);
    viewport()->setCursor(Qt::IBeamCursor);
    viewport()->setMouseTracking(true); // links react to the mouse
    viewport()->setAcceptDrops(true);    // text dragged in or within the editor
    viewport()->setAttribute(Qt::WA_OpaquePaintEvent);

    m_baseFont = baseFontFor(m_settings);
    setFont(m_baseFont);
    updateMetrics();
    updateMinimapGeometry();

    connect(m_document, &Document::contentsChanged, this, &EditorView::onContentsChanged);
    connect(m_document, &Document::writeProtectionChanged, viewport(), qOverload<>(&QWidget::update));
    connect(m_document, &Document::lineCountChanged, this, [this] {
        updateGutterWidth();
        updateScrollBars();
    });
    connect(m_document, &Document::indexingFinished, this, [this] {
        updateScrollBars(); // from byte positions to lines
        viewport()->update();
    });
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int value) {
        if (!m_settingTop) { // moved by the user
            if (m_document->isIndexing())
                m_topStart = lineStartAt(qint64(double(value) / kPositionSteps * double(m_document->size())));
            else
                m_topStart = m_document->lineStart(m_folds.lineAtVisibleIndex(value));
            m_topRow = 0;
            m_topPixel = 0;
        }
        emit viewportChanged();
    });
    connect(this, &EditorView::viewportChanged, m_minimap, qOverload<>(&QWidget::update));
    connect(&ImageCache::instance(), &ImageCache::loaded, this, [this] {
        invalidateLayouts(); // image sizes
        viewport()->update();
    });
    // Everything that changes the text or the structure tree changes layouts.
    connect(m_document, &Document::contentsChanged, this, &EditorView::invalidateLayouts);
    // Bookmarks and highlights are drawn, not laid out: a repaint is enough.
    const auto marksChanged = [this] {
        viewport()->update();
        m_minimap->invalidate();
    };
    connect(m_document->marks(), &TextMarks::bookmarksChanged, this, marksChanged);
    connect(m_document->marks(), &TextMarks::highlightsChanged, this, marksChanged);
    connect(m_document->marks(), &TextMarks::notesChanged, this, [this, marksChanged] {
        updateMinimapGeometry(); // the column comes with the first note and goes with the last
        marksChanged();
    });
    connect(m_document->marks(), &TextMarks::notesMoved, viewport(), qOverload<>(&QWidget::update));
    connect(m_document->marks(), &TextMarks::markersChanged, this, marksChanged);
    connect(m_document->marks(), &TextMarks::markersMoved, this, marksChanged);
    connect(m_document, &Document::textEdited, this, &EditorView::invalidateLayouts);
    connect(m_document, &Document::reset, this, &EditorView::invalidateLayouts);
    // The selected text is counted in the whole document.
    m_occurrences = new OccurrenceCounter(m_document, this);
    connect(m_occurrences, &OccurrenceCounter::counted, m_minimap, qOverload<>(&QWidget::update));
    connect(this, &EditorView::caretPositionChanged, this, [this] {
        if (isLargeFile() && m_settings.largeFile.noOccurrences) { // large-file mode
            m_occurrences->setNeedle({}, false);
            return;
        }
        const Occurrence occurrence = currentOccurrence();
        m_occurrences->setNeedle(occurrence.needle, occurrence.wholeWord);
    });
    connect(m_document, &Document::reset, this, [this] {
        m_indentationDetected = false;
        emit indentationChanged();
    });
    connect(m_structure, &DocumentStructure::structureChanged, this, &EditorView::invalidateLayouts);
    // Names of parameters follow the caret and the analysis.
    connect(this, &EditorView::caretPositionChanged, this, &EditorView::updateInlayHints);
    connect(m_structure, &DocumentStructure::structureChanged, this, &EditorView::updateInlayHints);
}

// ---------------------------------------------------------------- settings

void EditorView::setFormat(FormatPlugin *format)
{
    if (format == m_structure->format())
        return;
    m_highlighter.reset(format ? format->createHighlighter() : nullptr);
    invalidateLayouts();
    unfoldAll();
    m_structure->setFormat(format);
    updateGutterWidth();
    viewport()->update();
}

void EditorView::setBinaryAnalysis(BinaryAnalysis *analysis)
{
    if (m_binary)
        disconnect(m_binary, nullptr, this, nullptr);
    m_binary = analysis;
    if (m_binary)
        connect(m_binary, &BinaryAnalysis::changed, viewport(), qOverload<>(&QWidget::update));
    viewport()->update();
}

FormatPlugin *EditorView::format() const
{
    return m_structure->format();
}

void EditorView::setSettings(const EditorSettings &settings)
{
    m_userSettings = settings;
    applySettings(effectiveSettings());
}

EditorSettings EditorView::effectiveSettings() const
{
    EditorSettings s = m_userSettings;
    if (!m_reading)
        return s;
    // Reading: rendered, wrapped, nothing that helps typing or marks the caret's place.
    s.autoFormat = true;
    if (s.wrapMode == WrapMode::Off)
        s.wrapMode = WrapMode::WindowWidth;
    s.highlightCurrentLine = false;
    s.highlightOccurrences = false;
    s.highlightBlock = false;
    s.showHints = false;
    s.showInlayHints = false;
    s.autoCompletion = false;
    s.ghostText = false;
    s.autoSign = false;
    s.showWhitespace = false;
    s.showLineEndings = false;
    s.showPageGuide = false;
    s.gutterColors = false;
    s.caretBlinking = false;
    s.clickableLinks = true;
    if (bareGutter()) {
        s.showLineNumbers = false;
        s.showChangeBar = false;
    }
    return s;
}

void EditorView::setReadingView(bool on)
{
    if (on == m_reading)
        return;
    m_reading = on;
    m_document->setReading(on);
    hideCompletions();
    clearInlineSuggestion();
    m_extraCursors.clear();
    applySettings(effectiveSettings());
    invalidateLayouts();
    updateGutterWidth();
    viewport()->update();
}

void EditorView::setReadingGutter(bool on)
{
    if (on == m_readingGutter)
        return;
    m_readingGutter = on;
    applySettings(effectiveSettings());
    updateGutterWidth();
    viewport()->update();
}

void EditorView::applySettings(const EditorSettings &settings)
{
    if (settings == m_settings)
        return;
    const bool fontChanged = settings.fontFamily != m_settings.fontFamily
                             || settings.fontPointSize != m_settings.fontPointSize;
    m_settings = settings;
    // Large-file mode: above the limit no structure analysis, if so chosen.
    const LargeFileMode &large = m_settings.largeFile;
    m_structure->setMaxAnalyzedSize(large.noStructure && large.limitBytes > 0 ? large.limitBytes
                                                                              : DocumentStructure::kAnalyzedSizeCeiling);
    m_minimap->invalidate();
    invalidateLayouts();
    updateInlayHints();
    if (fontChanged) {
        m_baseFont = baseFontFor(m_settings);
        QFont zoomed = m_baseFont;
        zoomed.setPointSizeF(m_baseFont.pointSizeF() * m_zoomPercent / 100.0);
        setFont(zoomed);
    }
    updateMetrics();
    updateMinimapGeometry();
    m_minimap->invalidate();
    ensureCaretVisible();
}

void EditorView::setDisplayFilters(DisplayFilterSet *filters)
{
    if (m_filters)
        disconnect(m_filters, nullptr, this, nullptr);
    m_filters = filters;
    invalidateLayouts();
    if (m_filters)
        connect(m_filters, &DisplayFilterSet::changed, this, [this] {
            invalidateLayouts();
            viewport()->update();
        });
    viewport()->update();
}

void EditorView::setZoomPercent(int percent)
{
    percent = std::clamp(percent, kMinZoom, kMaxZoom);
    if (percent == m_zoomPercent)
        return;
    m_zoomPercent = percent;
    QFont zoomed = m_baseFont;
    zoomed.setPointSizeF(m_baseFont.pointSizeF() * percent / 100.0);
    setFont(zoomed); // triggers updateMetrics() through the FontChange event
    ensureCaretVisible();
}

void EditorView::updateMetrics()
{
    invalidateLayouts();
    m_controlAdvance.fill(0);
    m_controlBoxes.clear();
    const QFontMetricsF metrics(font());
    m_lineHeight = std::max(1, int(std::ceil(metrics.height())));
    m_ascent = metrics.ascent();
    m_spaceWidth = metrics.horizontalAdvance(QLatin1Char(' '));
    for (int c = 0; c < 128; ++c)
        m_asciiAdvance[size_t(c)] = metrics.horizontalAdvance(QChar(c));
    m_advanceCache.clear();
    m_clusterAdvanceCache.clear();
    m_styledAdvanceCache.clear();
    m_controlFont = font();
    m_controlFont.setPointSizeF(font().pointSizeF() * 0.75);
    m_widestLine = 0;
    updateGutterWidth();
    updateScrollBars();
    viewport()->update();
}

void EditorView::updateGutterWidth()
{
    int numbersWidth = 4;
    if (m_settings.showLineNumbers) {
        const int digits = std::max<int>(3, int(QString::number(m_document->lineCount()).size()));
        numbersWidth = int(std::ceil(QFontMetricsF(font()).horizontalAdvance(QLatin1Char('9')) * digits)) + 12;
    }
    // bookmarks | line numbers | gap | change bar | gap | fold margin (with a format) | gap
    m_colorColumnWidth = gutterColorsShown() ? kColorColumnWidth : 0;
    int gutterWidth = kBookmarkWidth + numbersWidth + m_colorColumnWidth + (m_settings.showChangeBar ? 2 + kChangeBarWidth : 0) + 2;
    int foldMarginX = m_highlighter ? gutterWidth : -1;
    if (m_highlighter)
        gutterWidth += kFoldMarginWidth;
    gutterWidth += 4;
    int annotationX = -1;
    if (bareGutter()) { // the reading view without line numbers: a margin like a page's
        gutterWidth = 16;
        numbersWidth = 0;
        m_colorColumnWidth = 0;
        foldMarginX = -1;
    } else if (!m_annotations.empty()) {
        // As wide as the longest text, at most about 32 characters.
        const QFontMetricsF metrics(font());
        qreal widest = 0;
        for (const LineAnnotation &annotation : m_annotations)
            widest = std::max(widest, metrics.horizontalAdvance(annotation.text));
        m_annotationWidth = int(std::ceil(std::min(widest, metrics.horizontalAdvance(QLatin1Char('M')) * 32))) + 12;
        annotationX = gutterWidth;
        gutterWidth += m_annotationWidth + 2;
    }
    if (numbersWidth != m_numbersWidth || gutterWidth != m_gutterWidth || foldMarginX != m_foldMarginX || annotationX != m_annotationX) {
        m_annotationX = annotationX;
        m_foldMarginX = foldMarginX;
        m_numbersWidth = numbersWidth;
        m_gutterWidth = gutterWidth;
        updateScrollBars();
        viewport()->update();
    }
}

bool EditorView::notesColumnShown() const
{
    return m_notesColumn->isEditing() || (m_settings.showNotes && !m_document->marks()->notes().empty());
}

QString EditorView::addNote(const QString &author)
{
    const auto [start, end] = std::minmax(m_anchor, m_caret);
    const QString id = m_notesColumn->addNote(start, end, author); // the column appears (editingChanged)
    viewport()->update();
    return id;
}

void EditorView::updateMinimapGeometry()
{
    const int notes = notesColumnShown() ? std::max(120, m_settings.notesWidth) : 0;
    if (m_settings.showMinimap) {
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff); // the minimap is the scroll bar
        setViewportMargins(0, 0, m_settings.minimapWidth + notes, 0);
        const QRect area = viewport()->geometry();
        m_minimap->setGeometry(area.right() + 1, area.top(), m_settings.minimapWidth, area.height());
        m_minimap->show();
    } else {
        m_minimap->hide();
        setViewportMargins(0, 0, notes, 0);
        setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    }
    if (notes > 0) {
        const QRect area = viewport()->geometry();
        const int left = area.right() + 1 + (m_settings.showMinimap ? m_settings.minimapWidth : 0);
        m_notesColumn->setGeometry(left, area.top(), notes, area.height());
        m_notesColumn->show();
    } else {
        m_notesColumn->hide();
    }
}

int EditorView::fullyVisibleRows() const
{
    return std::max(1, viewport()->height() / m_lineHeight);
}

int EditorView::textAreaWidth() const
{
    return std::max(1, viewport()->width() - m_gutterWidth - kTextMargin);
}

qreal EditorView::textOriginX() const
{
    return m_gutterWidth + kTextMargin - horizontalScrollBar()->value();
}

qreal EditorView::wrapWidth() const
{
    switch (m_settings.wrapMode) {
    case WrapMode::Off:
        return 0;
    case WrapMode::WindowWidth:
        return std::max<qreal>(8 * m_spaceWidth, textAreaWidth() - m_spaceWidth);
    case WrapMode::PageWidth:
        return std::max(1, m_settings.pageWidthColumns) * m_spaceWidth;
    }
    return 0;
}

void EditorView::updateScrollBars()
{
    const int visible = fullyVisibleRows();
    QScrollBar *vertical = verticalScrollBar();
    if (m_document->isIndexing()) {
        // Not all line numbers are known yet: the scroll bar stands for the byte position.
        vertical->setRange(0, kPositionSteps);
        vertical->setPageStep(kPositionSteps / 50);
        vertical->setSingleStep(1);
    } else {
        const qint64 count = m_document->lineCount() - m_folds.hiddenCount(); // visible lines
        // With varying rows, lines have different heights; allow scrolling until the last line is at the top.
        const qint64 maxFirst = rowsVary() ? count - 1 : count - visible;
        vertical->setRange(0, int(std::clamp<qint64>(maxFirst, 0, INT_MAX)));
        vertical->setPageStep(visible);
        vertical->setSingleStep(1);
    }
    syncScrollBar();

    if (m_settings.wrapMode == WrapMode::WindowWidth) {
        if (horizontalScrollBarPolicy() != Qt::ScrollBarAlwaysOff)
            setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        horizontalScrollBar()->setRange(0, 0);
    } else {
        if (horizontalScrollBarPolicy() != Qt::ScrollBarAsNeeded)
            setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        const int width = textAreaWidth();
        horizontalScrollBar()->setRange(0, std::max(0, int(std::ceil(m_widestLine + 2 * m_spaceWidth)) - width));
        horizontalScrollBar()->setPageStep(width);
        horizontalScrollBar()->setSingleStep(std::max(1, int(2 * m_spaceWidth)));
    }
}

void EditorView::syncScrollBar()
{
    qint64 value = 0;
    if (m_document->isIndexing())
        value = qint64(double(m_topStart) / double(std::max<qint64>(1, m_document->size())) * kPositionSteps);
    else
        value = m_folds.visibleIndex(std::max<qint64>(0, m_document->lineOfOffset(m_topStart)));
    m_settingTop = true;
    verticalScrollBar()->setValue(int(std::clamp<qint64>(value, 0, INT_MAX)));
    m_settingTop = false;
}

qint64 EditorView::firstVisibleLine() const
{
    return m_document->lineOfOffset(m_topStart);
}

void EditorView::scrollToLine(qint64 line)
{
    line = std::clamp<qint64>(line, 0, std::max<qint64>(0, m_document->lineCount() - 1));
    if (m_folds.isHidden(line))
        line = m_folds.lineAtVisibleIndex(m_folds.visibleIndex(line));
    setTop(m_document->lineStart(line), 0);
}

void EditorView::scrollToLinePixel(qint64 line, int pixel)
{
    setTop(m_document->lineStart(std::max<qint64>(0, line)), 0, pixel);
}

void EditorView::setTheme(const EditorTheme &theme)
{
    m_theme = theme;
    m_notesColumn->setTheme(theme);
    invalidateLayouts();
    viewport()->update();
}

qreal EditorView::characterX(qint64 offset) const
{
    const LineLayout layout = layoutAt(offset);
    const auto unit = std::lower_bound(layout.units.begin(), layout.units.end(), qint32(offset - layout.start),
                                       [](const DisplayUnit &u, qint32 value) { return u.byteOffset < value; });
    if (unit == layout.units.end())
        return layout.x.empty() ? 0 : layout.x.back() + layout.advance.back();
    return layout.x[size_t(unit - layout.units.begin())];
}

void EditorView::setPrinting(bool printing)
{
    if (m_printing == printing)
        return;
    m_printing = printing;
    invalidateLayouts();
    viewport()->update();
}

void EditorView::showForPrinting(const PrintPosition &top)
{
    m_topStart = std::clamp<qint64>(top.start, 0, m_document->size());
    m_topRow = std::max(0, top.row);
    m_topPixel = 0;
}

EditorView::PrintPosition EditorView::nextPrintPage(const PrintPosition &top, int height, qint64 end, bool formFeedBreaks) const
{
    PrintPosition next{-1, 0, 0};
    qint64 position = top.start;
    int row = top.row;
    int used = 0;
    bool first = true;
    while (position >= 0) {
        const LineLayout layout = layoutAt(position);
        if (formFeedBreaks && !first && row == 0 && layout.bytes.contains('\f')) {
            next = {position, 0, used};
            return next;
        }
        for (; row < layout.rowCount(); ++row) {
            const int h = rowHeight(layout, row);
            if (used + h > height && !first) {
                next = {position, row, used};
                return next;
            }
            used += h;
            first = false;
        }
        if (!layout.hasEnding || layout.next >= end || layout.next >= m_document->size())
            break;
        position = layout.next;
        row = 0;
    }
    next.height = used;
    return next;
}

void EditorView::requestImages(qint64 start, qint64 end) const
{
    qint64 position = std::clamp<qint64>(start, 0, m_document->size());
    while (true) {
        const LineLayout layout = layoutAt(position); // looks the line's images up
        if (!layout.hasEnding || layout.next >= end || layout.next >= m_document->size())
            return;
        position = layout.next;
    }
}

void EditorView::setTopPosition(qint64 line, int row)
{
    setTop(m_document->lineStart(std::max<qint64>(0, line)), row);
}

void EditorView::setTop(qint64 lineStart, int row, int pixel)
{
    lineStart = std::clamp<qint64>(lineStart, 0, m_document->size());
    const qint64 asked = lineStart;
    // Without varying rows the last line stops at the bottom of the view (once lines are known).
    if (!rowsVary() && !m_document->isIndexing()) {
        const qint64 maxIndex =
            std::max<qint64>(0, m_document->lineCount() - m_folds.hiddenCount() - fullyVisibleRows());
        const qint64 line = m_document->lineOfOffset(lineStart);
        if (line >= 0 && m_folds.visibleIndex(line) > maxIndex) {
            lineStart = m_document->lineStart(m_folds.lineAtVisibleIndex(maxIndex));
            row = 0;
        }
    }
    m_topStart = lineStart;
    m_topRow = std::max(0, row);
    m_topPixel = 0;
    if (pixel > 0 && lineStart == asked) {
        const LineLayout layout = layoutAt(m_topStart);
        m_topPixel = std::clamp(pixel, 0, std::max(0, rowHeight(layout, std::min(m_topRow, layout.rowCount() - 1)) - 1));
    }
    syncScrollBar();
    viewport()->update();
    emit viewportChanged();
}

// ---------------------------------------------------------------- layout

QFont EditorView::styledFont(quint8 style, quint8 size) const
{
    QFont styled = font();
    styled.setBold(style & StyleBold);
    styled.setItalic(style & StyleItalic);
    styled.setStrikeOut(style & StyleStrikethrough);
    styled.setUnderline(style & StyleUnderline);
    if (size > 0)
        styled.setPointSizeF(font().pointSizeF() * headingScale(size));
    return styled;
}

qreal EditorView::headingScale(int level)
{
    // Like GitHub, a little smaller: levels 1-4 are larger than the text, 5 and 6 are not.
    static constexpr qreal scales[] = {1.0, 1.8, 1.5, 1.25, 1.1, 1.0, 0.95};
    return scales[std::clamp(level, 0, 6)];
}

qreal EditorView::unitAdvance(const DisplayUnit &unit, qreal x, quint8 style, quint8 size) const
{
    switch (unit.kind) {
    case DisplayUnit::Kind::Text: {
        if ((style & (StyleBold | StyleItalic)) || size > 0) {
            const quint8 shape = style & (StyleBold | StyleItalic);
            const quint64 key = (quint64(shape | (size << 4)) << 32) | unit.codePoint;
            auto it = m_styledAdvanceCache.constFind(key);
            if (it == m_styledAdvanceCache.cend()) {
                QString text;
                appendCodePoint(text, unit.codePoint);
                it = m_styledAdvanceCache.insert(key, QFontMetricsF(styledFont(shape, size)).horizontalAdvance(text));
            }
            return *it;
        }
        if (unit.codePoint < 128)
            return m_asciiAdvance[unit.codePoint];
        auto it = m_advanceCache.constFind(unit.codePoint);
        if (it == m_advanceCache.cend()) {
            QString text;
            appendCodePoint(text, unit.codePoint);
            it = m_advanceCache.insert(unit.codePoint, QFontMetricsF(font()).horizontalAdvance(text));
        }
        return *it;
    }
    case DisplayUnit::Kind::Tab: {
        const qreal tabWidth = this->tabWidth() * m_spaceWidth;
        return (std::floor(x / tabWidth) + 1) * tabWidth - x;
    }
    case DisplayUnit::Kind::Control:
        if (!m_settings.showControlCharacters)
            return 0;
        [[fallthrough]];
    case DisplayUnit::Kind::Invalid: {
        qreal &advance = m_controlAdvance[size_t((unit.kind == DisplayUnit::Kind::Invalid ? 256 : 0) + unit.byte)];
        if (advance == 0)
            advance = QFontMetricsF(m_controlFont).horizontalAdvance(unitLabel(unit)) + 6;
        return advance;
    }
    }
    return 0;
}

QString EditorView::unitLabel(const DisplayUnit &unit) const
{
    return unit.kind == DisplayUnit::Kind::Control ? controlCharacterName(unit.byte) : invalidByteLabel(unit.byte);
}

EditorView::LineLayout EditorView::layoutLine(qint64 line) const
{
    const auto starts = m_document->lineStarts(line, 2);
    if (starts.empty())
        return layoutRange(m_document->size(), m_document->size(), false);
    const bool hasEnding = starts.size() > 1;
    return layoutRange(starts[0], hasEnding ? starts[1] : m_document->size(), hasEnding);
}

EditorView::LineLayout EditorView::layoutAt(qint64 offset) const
{
    if (const qint64 line = m_document->lineOfOffset(offset); line >= 0)
        return layoutLine(line);
    return layoutRange(lineStartAt(offset), m_document->size(), false); // finds its own end
}

qint64 EditorView::lineStartAt(qint64 offset) const
{
    offset = std::clamp<qint64>(offset, 0, m_document->size());
    if (const qint64 line = m_document->lineOfOffset(offset); line >= 0)
        return m_document->lineStart(line);
    // Beyond the index: look back for the line break before `offset`.
    for (qint64 end = offset; end > 0;) {
        const qint64 from = std::max<qint64>(0, end - kLineEndProbeBytes);
        const QByteArray chunk = m_document->read(from, end - from);
        if (const qsizetype newline = chunk.lastIndexOf('\n'); newline >= 0)
            return from + newline + 1;
        if (offset - from >= kMaxLayoutBytes)
            return from; // a very long line: start inside it
        end = from;
    }
    return 0;
}

qint64 EditorView::nextLineStart(const LineLayout &layout) const
{
    if (!layout.hasEnding)
        return -1;
    if (!m_folds.isEmpty()) {
        if (const qint64 line = m_document->lineOfOffset(layout.start); line >= 0) {
            const qint64 next = m_folds.nextVisible(line);
            return next < m_document->lineCount() ? m_document->lineStart(next) : -1;
        }
    }
    return layout.next;
}

qint64 EditorView::previousLineStart(qint64 lineStart) const
{
    if (lineStart <= 0)
        return -1;
    if (!m_folds.isEmpty()) {
        if (const qint64 line = m_document->lineOfOffset(lineStart); line >= 0) {
            const qint64 previous = m_folds.previousVisible(line);
            return previous >= 0 ? m_document->lineStart(previous) : -1;
        }
    }
    return lineStartAt(lineStart - 1);
}

bool EditorView::contains(const LineLayout &layout, qint64 offset)
{
    return offset >= layout.start && (offset < layout.next || !layout.hasEnding);
}

quint64 EditorView::layoutStamp() const
{
    // Inputs that are not events: the width (wrapping, image sizes) and an image being resized.
    // The caret is not part of it: layoutRange() drops only the lines it changes.
    quint64 stamp = m_layoutSerial;
    const auto mix = [&stamp](quint64 value) { stamp = (stamp ^ value) * 0x100000001B3ULL; };
    mix(quint64(viewport()->width()));
    mix(quint64(m_gutterWidth));
    mix(quint64(rendering()));
    mix(quint64(m_resizeImage + 1));
    mix(quint64(m_resizeWidth * 16));
    return stamp;
}

EditorView::LineLayout EditorView::layoutRange(qint64 start, qint64 next, bool hasEnding) const
{
    const quint64 stamp = layoutStamp();
    if (stamp != m_layoutCacheStamp) {
        m_layoutCache.clear();
        m_layoutCacheStamp = stamp;
        m_layoutCaret = m_caret;
        m_layoutAnchor = m_anchor;
    } else if (rendering() && (m_caret != m_layoutCaret || m_anchor != m_layoutAnchor)) {
        // In the rendered view the lines with the caret or the selection show their markup, and
        // so does a whole block (a code block, a table) the caret is in. Only those lines, before
        // and after the move, are laid out again, and only if they render anything: clearing
        // everything made every arrow key in a page with a huge line lay that line out again
        // (minified scripts, 850 KB).
        const auto span = [this](qint64 a, qint64 b) {
            qint64 from = std::min(a, b);
            qint64 to = std::max(a, b);
            if (const BlockDecoration *block = blockAt(from))
                from = std::min(from, block->start);
            if (const BlockDecoration *block = blockAt(to))
                to = std::max(to, block->end);
            return std::pair<qint64, qint64>(from, to);
        };
        const auto before = span(m_layoutCaret, m_layoutAnchor);
        const auto now = span(m_caret, m_anchor);
        const auto touches = [](const std::pair<qint64, qint64> &range, qint64 lineStart, qint64 lineNext) {
            return lineStart <= range.second && lineNext >= range.first;
        };
        for (auto it = m_layoutCache.begin(); it != m_layoutCache.end();) {
            if (it->layout.caretShaped && (touches(before, it.key(), it->next) || touches(now, it.key(), it->next)))
                it = m_layoutCache.erase(it);
            else
                ++it;
        }
        m_layoutCaret = m_caret;
        m_layoutAnchor = m_anchor;
    }
    if (const auto it = m_layoutCache.constFind(start);
        it != m_layoutCache.cend() && it->next == next && it->hasEnding == hasEnding)
        return it->layout;
    LineLayout layout = layoutLineUncached(start, next, hasEnding);
    if (m_layoutCache.size() >= 400)
        m_layoutCache.clear(); // more lines than any screen shows: start again
    m_layoutCache.insert(start, CachedLayout{next, hasEnding, layout});
    return layout;
}

SyntaxHighlighter *EditorView::highlighterAt(qint64 start, bool *inCode) const
{
    *inCode = false;
    if (const BlockDecoration *block = m_highlighter ? blockAt(start) : nullptr;
        block && block->kind == BlockDecoration::Kind::Code && start != block->start) {
        if (SyntaxHighlighter *language = languageHighlighter(block->language)) {
            *inCode = true;
            return language;
        }
    }
    return m_highlighter.get();
}

const std::vector<EmbeddedRange> &EditorView::embeddedParts() const
{
    return m_structure->isPending() && m_embeddedMoved ? m_movedEmbedded : m_structure->embedded();
}

FormatPlugin *EditorView::formatAt(qint64 offset) const
{
    const std::vector<EmbeddedRange> &parts = embeddedParts();
    if (!parts.empty()) {
        const qint64 at = offset > 0 ? offset - 1 : 0; // the character before the caret
        const auto it = std::upper_bound(parts.begin(), parts.end(), at,
                                         [](qint64 value, const EmbeddedRange &part) { return value < part.end; });
        if (it != parts.end() && it->start <= at)
            if (FormatPlugin *format = m_structure->embeddedFormat(it->language))
                return format;
    }
    return m_structure->format();
}

void EditorView::addEmbeddedBreaks(qint64 start, QByteArrayView line, const std::vector<Token> &tokens,
                                   std::vector<LineBreak> &breaks) const
{
    // The content of an element in another language (a script, a style sheet: right after a
    // '>' or going on from an earlier line, not an attribute's value) is formatted by that
    // language, one level below the row its host gave it. The host's own rows never split it.
    const std::vector<EmbeddedRange> &parts = embeddedParts();
    if (parts.empty())
        return;
    const qint64 end = start + line.size();
    bool added = false;
    auto it = std::upper_bound(parts.begin(), parts.end(), start, [](qint64 value, const EmbeddedRange &part) { return value < part.end; });
    for (; it != parts.end() && it->start < end; ++it) {
        const qsizetype a = qsizetype(std::max(it->start, start) - start);
        const qsizetype b = qsizetype(std::min(it->end, end) - start);
        qsizetype before = a - 1;
        while (before >= 0 && (line[before] == ' ' || line[before] == '\t'))
            --before;
        FormatPlugin *format = m_structure->embeddedFormat(it->language);
        if (b - a < 2 || (before >= 0 && line[before] != '>') || !format)
            continue;
        std::erase_if(breaks, [&](const LineBreak &host) { return host.offset > a && host.offset < b; });
        std::vector<Token> own;
        for (const Token &token : tokens)
            if (token.start >= a && token.start < b)
                own.push_back({token.start - a, std::min(token.length, b - token.start), token.kind, token.style});
        std::vector<LineBreak> inner;
        format->formatLine(line.sliced(a, b - a), own, inner);
        int base = 0; // the depth of the host's row the part starts in
        for (const LineBreak &host : breaks)
            if (host.offset <= a + 1 || (host.offset <= b && host.offset - a <= 64 && std::all_of(line.begin() + a, line.begin() + host.offset,
                                                                                       [](char c) { return c == ' ' || c == '\t'; })))
                base = host.depth;
        for (const LineBreak &row : inner)
            breaks.push_back({row.offset + a, row.depth + base});
        added = added || !inner.empty();
    }
    if (added) {
        std::stable_sort(breaks.begin(), breaks.end(), [](const LineBreak &x, const LineBreak &y) { return x.offset < y.offset; });
        breaks.erase(std::unique(breaks.begin(), breaks.end(), [](const LineBreak &x, const LineBreak &y) { return x.offset == y.offset; }),
                     breaks.end());
    }
}

void EditorView::highlightWithEmbedded(SyntaxHighlighter *highlighter, bool inCode, qint64 start, QByteArrayView line,
                                       std::vector<Token> &tokens) const
{
    const std::vector<EmbeddedRange> &parts = inCode ? std::vector<EmbeddedRange>{} : embeddedParts();
    const qint64 end = start + line.size();
    auto it = parts.empty() ? parts.end()
                            : std::upper_bound(parts.begin(), parts.end(), start,
                                               [](qint64 value, const EmbeddedRange &part) { return value < part.end; });
    if (it == parts.end() || it->start >= std::max(end, start + 1)) {
        highlighter->highlightLine(line, tokens);
        return;
    }
    // Each piece of the line in its own language; the host's highlighter only sees its pieces.
    const auto piece = [&](SyntaxHighlighter *h, qsizetype a, qsizetype b) {
        if (!h || b <= a)
            return;
        std::vector<Token> own;
        h->highlightLine(line.sliced(a, b - a), own);
        for (Token token : own) {
            token.start += a;
            tokens.push_back(token);
        }
    };
    qsizetype position = 0;
    for (; it != parts.end() && it->start < end; ++it) {
        const qsizetype a = qsizetype(std::max(it->start, start) - start);
        const qsizetype b = qsizetype(std::min(it->end, end) - start);
        piece(highlighter, position, a);
        SyntaxHighlighter *embedded = languageHighlighter(it->language);
        piece(embedded ? embedded : highlighter, a, b);
        position = std::max(position, b);
    }
    piece(highlighter, position, line.size());
}

void EditorView::spellLine(qint64 start, QByteArrayView bytes, const std::vector<Token> &tokens, bool inCode,
                           std::vector<SpellWord> &words, std::vector<GrammarIssue> &grammar) const
{
    const FormatPlugin *format = m_structure->format();
    const QString formatId = inCode ? QStringLiteral("code") : format ? format->formatId() : QString();
    words = m_spell->words(bytes, m_document->textEncoding(), tokens, formatId);
    // Words the format says are no mistakes ("Exec", "cmd" in NSIS; plugin API 1.24).
    if (format && !inCode) {
        if (m_spellWordsFormat != format) {
            m_spellWordsFormat = format;
            m_spellWordsOfFormat.clear();
            if (const auto *list = static_cast<const QStringList *>(const_cast<FormatPlugin *>(format)->extension(kSpellingWordsExtension))) {
                for (const QString &word : *list)
                    m_spellWordsOfFormat.insert(word.toLower());
            }
        }
        if (!m_spellWordsOfFormat.isEmpty()) {
            std::erase_if(words,
                          [this](const SpellWord &word) { return m_spellWordsOfFormat.contains(word.text.toLower()); });
        }
    }
    if (m_spell->isGrammarEnabled() && !inCode)
        grammar = m_spell->grammar(bytes, m_document->textEncoding(), tokens, formatId);
    // Checked selections: their words as text, in their language.
    const qint64 lineEnd = start + bytes.size();
    for (const SpellRange &range : m_spellRanges) {
        if (range.end <= start || range.start >= lineEnd)
            continue;
        const auto inside = [&](const SpellWord &word) {
            return start + word.start >= range.start && start + word.start + word.length <= range.end;
        };
        std::erase_if(words, inside);
        for (SpellWord &word : m_spell->words(bytes, m_document->textEncoding(), {}, QStringLiteral("text"))) {
            if (inside(word)) {
                word.language = range.language;
                words.push_back(std::move(word));
            }
        }
        std::sort(words.begin(), words.end(),
                  [](const SpellWord &a, const SpellWord &b) { return a.start < b.start; });
    }
}

std::vector<EditorView::SpellingIssue> EditorView::spellingIssues(qint64 maxBytes, bool *pending) const
{
    std::vector<SpellingIssue> issues;
    if (pending)
        *pending = false;
    if (!m_spell || (!m_spell->isEnabled() && !m_spell->isGrammarEnabled())
        || (isLargeFile() && m_settings.largeFile.noSpelling))
        return issues;
    const QByteArray text = m_document->read(0, std::min(m_document->size(), maxBytes));
    const Encoding encoding = m_document->textEncoding();
    std::vector<Token> tokens;
    std::vector<SpellWord> words;
    std::vector<GrammarIssue> grammar;
    for (qsizetype start = 0; start < text.size();) {
        qsizetype end = text.indexOf('\n', start);
        const qsizetype next = end < 0 ? text.size() : end + 1;
        if (end < 0)
            end = text.size();
        if (end > start && text[end - 1] == '\r')
            --end;
        const QByteArrayView line = QByteArrayView(text).sliced(start, end - start);
        if (!line.isEmpty()) {
            bool inCode = false;
            tokens.clear();
            if (SyntaxHighlighter *highlighter = highlighterAt(start, &inCode))
                highlighter->highlightLine(line, tokens);
            words.clear();
            grammar.clear();
            spellLine(start, line, tokens, inCode, words, grammar);
            if (m_spell->isEnabled()) {
                for (const SpellWord &word : words) {
                    const SpellService::State state =
                        word.language.isEmpty() ? m_spell->state(word.text) : m_spell->stateIn(word.text, word.language);
                    if (state == SpellService::State::Unknown && pending)
                        *pending = true;
                    if (state == SpellService::State::Wrong)
                        issues.push_back({start + word.start, word.length, word.text, false, {}});
                }
            }
            for (const GrammarIssue &issue : grammar) {
                const QString seen = decodeToString(line.sliced(issue.start, std::min<qsizetype>(issue.length, line.size() - issue.start)).toByteArray(), encoding);
                issues.push_back({start + issue.start, issue.length, seen, true, issue.message});
            }
        }
        start = next;
    }
    return issues;
}

EditorView::LineLayout EditorView::layoutLineUncached(qint64 start, qint64 next, bool hasEnding) const
{
    LineLayout layout;
    layout.start = start;
    layout.next = next;
    layout.hasEnding = hasEnding;
    layout.contentEnd = next;
    if (hasEnding) {
        layout.contentEnd = next - 1;
        if (layout.contentEnd > start && m_document->read(layout.contentEnd - 1, 1) == "\r")
            --layout.contentEnd;
    }
    if (!hasEnding) {
        // Either the last line, or the index does not know yet where this line ends
        // (huge file still being indexed): find the line break here, reading little.
        for (qint64 probe = kLineEndProbeBytes;; probe = kMaxLayoutBytes) {
            const QByteArray head = m_document->read(start, std::min(next - start, probe));
            if (const qsizetype newline = head.indexOf('\n'); newline >= 0) {
                layout.hasEnding = true;
                layout.next = start + newline + 1;
                layout.contentEnd = start + newline - (newline > 0 && head.at(newline - 1) == '\r' ? 1 : 0);
                break;
            }
            if (head.size() < probe || probe == kMaxLayoutBytes)
                break;
        }
    }
    layout.bytes = m_document->read(start, std::min(layout.contentEnd - start, kMaxLayoutBytes));
    layout.decodedEnd = start + layout.bytes.size();
    layout.units = decodeLine(layout.bytes, m_document->textEncoding());

    // Display filters: mark hidden units. Widths stay the same, only drawing changes.
    if (m_filters && m_filters->isActive() && !layout.units.empty()) {
        std::vector<qint32> offsets;
        const QString text = decodeToString(layout.bytes, m_document->textEncoding(), &offsets);
        for (const FilterRange &range : m_filters->ranges(text)) {
            const qint32 from = offsets[size_t(range.start)];
            const qint32 to = offsets[size_t(range.start + range.length)];
            auto unit = std::lower_bound(layout.units.begin(), layout.units.end(), from,
                                         [](const DisplayUnit &u, qint32 value) { return u.byteOffset < value; });
            if (layout.hidden.empty())
                layout.hidden.assign(layout.units.size(), 0);
            const quint8 style = range.style == FilterStyle::Blackout ? 2 : 1;
            for (; unit != layout.units.end() && unit->byteOffset < to; ++unit) {
                quint8 &hidden = layout.hidden[size_t(unit - layout.units.begin())];
                hidden = std::max(hidden, style);
            }
        }
    }

    // Syntax colors; a line of a fenced code block in its language's colors.
    std::vector<Token> tokens;
    bool inCode = false;
    SyntaxHighlighter *highlighter = highlighterAt(start, &inCode);
    if (highlighter && !layout.units.empty()) {
        highlightWithEmbedded(highlighter, inCode, start, layout.bytes, tokens);
        layout.colors.assign(layout.units.size(), 0);
        for (const Token &token : tokens) {
            quint8 code = quint8(1 + int(token.kind));
            if ((token.style & StyleLineTint) && !layout.tint) // a log line's background
                layout.tint = code;
            if (token.kind == TokenKind::Bracket) {
                if (const int depth = m_structure->bracketDepth(start + token.start); depth >= 0)
                    code = quint8(kBracketColor + depth % int(m_theme.bracketDepth.size()));
            }
            auto unit = std::lower_bound(layout.units.begin(), layout.units.end(), qint32(token.start),
                                         [](const DisplayUnit &u, qint32 value) { return u.byteOffset < value; });
            for (; unit != layout.units.end() && unit->byteOffset < token.start + token.length; ++unit) {
                const size_t index = size_t(unit - layout.units.begin());
                layout.colors[index] = code;
                if (token.style) {
                    if (layout.styles.empty())
                        layout.styles.assign(layout.units.size(), 0);
                    layout.styles[index] = token.style;
                }
            }
        }
        // Multi-line constructs of the tree (e.g. a fenced code block) win over the line's own tokens
        // (not over a code block's own language).
        for (const StyledRange *range : inCode ? std::vector<const StyledRange *>{} : m_structure->rangesIn(start, start + layout.bytes.size() + 1)) {
            for (size_t index = 0; index < layout.units.size(); ++index) {
                const qint64 offset = start + layout.units[index].byteOffset;
                if (offset < range->start || offset >= range->end)
                    continue;
                if (layout.styles.empty())
                    layout.styles.assign(layout.units.size(), 0);
                // Plain with a style adds it (Markdown emphasis over several lines); anything
                // else replaces the line's colors and styles.
                if (range->kind == TokenKind::Plain && range->style != 0) {
                    layout.styles[index] |= range->style;
                    continue;
                }
                layout.colors[index] = quint8(1 + int(range->kind));
                layout.styles[index] = range->style;
            }
        }
    }

    markGraphemeClusters(layout);
    const LineFormat lineFormat = m_highlighter && m_structure->format() && !layout.units.empty()
                                      ? m_structure->format()->lineFormat(layout.bytes)
                                      : LineFormat();
    if (rendering() && !layout.units.empty())
        applyRendering(layout, tokens, lineFormat);

    // Display formatting: rows forced by the format, with their indentation.
    std::vector<std::pair<int, qreal>> forced; // (unit index, x of the row)
    if (!tokens.empty() && formatting()) {
        std::vector<LineBreak> breaks;
        m_structure->format()->formatLine(layout.bytes, tokens, breaks);
        addEmbeddedBreaks(start, layout.bytes, tokens, breaks);
        if (!breaks.empty()) {
            qreal base = 0; // the line's own indentation
            for (const DisplayUnit &unit : layout.units) {
                if (charClass(unit) != Space)
                    break;
                base += unitAdvance(unit, base);
            }
            const qreal level = tabWidth() * m_spaceWidth;
            for (const LineBreak &lineBreak : breaks) {
                const auto unit = std::lower_bound(layout.units.begin(), layout.units.end(), qint32(lineBreak.offset),
                                                   [](const DisplayUnit &u, qint32 value) { return u.byteOffset < value; });
                if (unit != layout.units.end())
                    forced.emplace_back(int(unit - layout.units.begin()), std::max<qreal>(0, base + lineBreak.depth * level));
            }
        }
    }

    // Folding inside the formatted line: the rows of a folded block (up to the end of the
    // row with its closing bracket) collapse into a placeholder after the opening bracket.
    if (!forced.empty() && !m_inlineFolds.empty()) {
        const qint64 lineEnd = start + layout.bytes.size();
        auto fold = std::lower_bound(m_inlineFolds.begin(), m_inlineFolds.end(), std::pair<qint64, qint64>(start, -1));
        for (; fold != m_inlineFolds.end() && fold->first < lineEnd; ++fold) {
            const auto [open, close] = *fold;
            if (close >= lineEnd || close <= open)
                continue;
            const qint32 from = qint32(open - start + 1);
            if (!layout.collapsed.empty() && layout.collapsed[size_t(unitIndexAt(layout, open))] != 0)
                continue; // inside a block that is folded already
            // The folded part ends where the row after the closing bracket starts.
            qint32 to = qint32(layout.bytes.size());
            for (const auto &[unit, x] : forced) {
                if (layout.units[size_t(unit)].byteOffset > close - start) {
                    to = layout.units[size_t(unit)].byteOffset;
                    break;
                }
            }
            QString closing = decodeToString(layout.bytes.mid(close - start, to - (close - start)), m_document->textEncoding())
                                  .trimmed();
            if (closing.size() > 30)
                closing = closing.left(30) + QStringLiteral("…");
            const int first = unitIndexAt(layout, start + from);
            const int last = unitIndexAt(layout, start + to);
            if (first >= last)
                continue;
            if (layout.collapsed.empty())
                layout.collapsed.assign(layout.units.size(), 0);
            layout.collapsed[size_t(first)] = 1;
            for (int i = first + 1; i < last; ++i)
                layout.collapsed[size_t(i)] = 2;
            layout.placeholders.emplace_back(first, QStringLiteral("⋯ ") + closing);
            std::erase_if(forced, [first, last](const std::pair<int, qreal> &f) { return f.first >= first && f.first < last; });
        }
    }

    const size_t count = layout.units.size();
    layout.x.resize(count);
    layout.advance.resize(count);
    const qreal limit = wrapWidth();
    // Width of a unit at x: concealed markup has none, an image the image's width.
    const auto measure = [&](int j, qreal at, qreal rowIndent) -> qreal {
        if (!layout.concealed.empty()) {
            if (layout.concealed[size_t(j)] == 1)
                return 0;
            if (layout.concealed[size_t(j)] == 2) {
                for (LayoutObject &object : layout.objects) {
                    if (object.first == j) {
                        const qreal available = (limit > 0 ? limit : std::max(200, textAreaWidth() - 8)) - rowIndent;
                        if (object.object.kind == InlineObject::Kind::Text) { // as wide as its text, no margin
                            object.size = QSizeF(QFontMetricsF(font()).horizontalAdvance(object.object.text), 0);
                            return object.size.width();
                        }
                        object.size = object.object.kind == InlineObject::Kind::Contents
                                          ? contentsSize(object, available)
                                          : imageSize(object, available);
                        return object.size.width() + 4;
                    }
                }
            }
        }
        const qreal gap = std::find(layout.gapAfter.begin(), layout.gapAfter.end(), j) != layout.gapAfter.end()
                              ? m_spaceWidth
                              : 0;
        return gap + unitAdvance(layout.units[size_t(j)], at, layout.styles.empty() ? 0 : layout.styles[size_t(j)],
                                 layout.sizes.empty() ? 0 : layout.sizes[size_t(j)]);
    };
    // Wrapped rows of a list item start below its text (a hanging indent).
    const int hangingUnit = lineFormat.hangingIndent > 0
                                ? int(std::lower_bound(layout.units.begin(), layout.units.end(), qint32(lineFormat.hangingIndent),
                                                       [](const DisplayUnit &u, qint32 value) { return u.byteOffset < value; })
                                      - layout.units.begin())
                                : -1;
    int rowBegin = 0;
    int breakAfterSpace = -1; // first unit after the last blank in the current row
    qreal x = 0;
    qreal indent = 0;            // x where the current row starts
    size_t nextForced = 0;
    bool leadingBlanks = false;  // after a forced break: blanks there take no space
    for (int i = 0; i < int(count); ++i) {
        const DisplayUnit &unit = layout.units[size_t(i)];
        if (nextForced < forced.size() && forced[nextForced].first == i) {
            if (i > rowBegin) {
                layout.rowStarts.push_back(i);
                layout.rowIndents.push_back(forced[nextForced].second);
            } else {
                layout.rowIndents.back() = forced[nextForced].second;
            }
            rowBegin = i;
            indent = x = forced[nextForced].second;
            breakAfterSpace = -1;
            leadingBlanks = true;
            ++nextForced;
        }
        if (!layout.collapsed.empty() && layout.collapsed[size_t(i)] != 0) {
            // Folded away: no width, except the placeholder on the first unit.
            qreal advance = 0;
            if (layout.collapsed[size_t(i)] == 1) {
                for (const auto &[unitIndex, text] : layout.placeholders) {
                    if (unitIndex == i)
                        advance = QFontMetricsF(font()).horizontalAdvance(text) + 8 + m_spaceWidth;
                }
            }
            layout.x[size_t(i)] = x;
            layout.advance[size_t(i)] = advance;
            x += advance;
            continue;
        }
        if (layout.isConcealed(i)) {
            layout.x[size_t(i)] = x;
            layout.advance[size_t(i)] = 0;
            continue;
        }
        const bool joined = layout.isJoined(i);
        const bool cluster = layout.isJoined(i + 1);
        if (leadingBlanks && charClass(unit) == Space) {
            layout.x[size_t(i)] = x;
            layout.advance[size_t(i)] = 0;
            continue;
        }
        leadingBlanks = false;
        qreal advance = joined ? 0 : cluster ? clusterAdvance(layout, i) : measure(i, x, indent);
        // Rows wrap at the same right edge; deeply indented rows still get some room.
        if (limit > 0 && x + advance > std::max(limit, indent + 8 * m_spaceWidth) && i > rowBegin && !joined) {
            // Wrap after the last blank if there is one, otherwise inside the word.
            const int wrapAt = breakAfterSpace > rowBegin ? breakAfterSpace : i;
            if (hangingUnit > 0 && hangingUnit < wrapAt && layout.rowCount() == 1 && layout.x[size_t(hangingUnit)] < limit / 2)
                indent = std::max(indent, layout.x[size_t(hangingUnit)]);
            layout.rowStarts.push_back(wrapAt);
            layout.rowIndents.push_back(indent); // a wrapped row keeps the indentation
            rowBegin = wrapAt;
            breakAfterSpace = -1;
            x = indent;
            for (int j = wrapAt; j < i; ++j) { // move the carried-over units to the new row
                layout.x[size_t(j)] = x;
                if (!layout.isJoined(j) && !layout.isJoined(j + 1)) // tabs depend on x; clusters do not
                    layout.advance[size_t(j)] = measure(j, x, indent);
                x += layout.advance[size_t(j)];
            }
            advance = cluster ? clusterAdvance(layout, i) : measure(i, x, indent);
        }
        layout.x[size_t(i)] = x;
        layout.advance[size_t(i)] = advance;
        x += advance;
        if (charClass(unit) == Space)
            breakAfterSpace = i + 1;
    }

    // Names of parameters take room in front of their arguments.
    const std::vector<InlayHint> lineHints = inlayHintsOnAllLines() ? lineInlayHints(start, layout.bytes)
                                             : start == m_inlayLineStart ? m_inlays
                                                                         : std::vector<InlayHint>{};
    if (!lineHints.empty()) {
        const QFontMetricsF metrics(inlayFont());
        for (const InlayHint &hint : lineHints) {
            if (hint.offset < 0 || hint.offset > layout.bytes.size())
                continue;
            const int unit = unitIndexAt(layout, start + hint.offset);
            const int row = unit < int(count) ? layout.rowOfUnit(unit) : layout.rowCount() - 1;
            const qreal inlayX = unit < int(count) ? layout.x[size_t(unit)] : layout.rowWidth(row);
            const qreal width = metrics.horizontalAdvance(hint.text) + 6;
            layout.inlays.push_back({row, inlayX, width, hint.text, {}});
            for (int i = unit; i < layout.rowEnd(row); ++i)
                layout.x[size_t(i)] += width + 2;
        }
    }
    // A swatch in front of color values; short digit-only forms (#123) only in CSS.
    if ((m_settings.colorPreview || gutterColorsShown()) && count > 0 && !isLargeFile()) {
        const QString id = format() ? format()->formatId() : QString();
        const bool css = id == QLatin1String("css") || id == QLatin1String("scss") || id == QLatin1String("less");
        layout.colorLiterals = findColorLiterals(layout.bytes, css, 32);
    }
    if (m_settings.colorPreview && !layout.colorLiterals.empty()) {
        const qreal size = std::round(m_lineHeight * 0.62);
        for (const ColorLiteral &literal : layout.colorLiterals) {
            if (start + literal.start >= layout.decodedEnd)
                break;
            const int unit = unitIndexAt(layout, start + literal.start);
            if (unit >= int(count))
                break;
            const int row = layout.rowOfUnit(unit);
            layout.inlays.push_back({row, layout.x[size_t(unit)], size, QString(), literal.color});
            for (int i = unit; i < layout.rowEnd(row); ++i)
                layout.x[size_t(i)] += size + 3;
        }
    }
    // The words spell checking looks at; a fenced code block's lines are code.
    if (m_spell && (m_spell->isEnabled() || m_spell->isGrammarEnabled()) && !layout.units.empty()
        && !(isLargeFile() && m_settings.largeFile.noSpelling)) { // large-file mode
        spellLine(start, layout.bytes, tokens, inCode, layout.spellWords, layout.grammarIssues);
    }
    // The inline preview takes room at the caret; the rest of its row moves right.
    if (!m_ghostText.isEmpty() && m_ghostOffset >= start && m_ghostOffset <= start + layout.bytes.size()) {
        const int unit = unitIndexAt(layout, m_ghostOffset);
        const int row = unit < int(count) ? layout.rowOfUnit(unit) : layout.rowCount() - 1;
        layout.ghostRow = row;
        layout.ghostX = unit < int(count) ? layout.x[size_t(unit)] : layout.rowWidth(row);
        const qreal width = QFontMetricsF(font()).horizontalAdvance(m_ghostText);
        for (int i = unit; i < layout.rowEnd(row); ++i)
            layout.x[size_t(i)] += width;
    }
    // Compare mode: filler rows above the line (and after the last line) align both sides.
    if (m_diff) {
        if (const qint64 line = m_document->lineOfOffset(start); line >= 0) {
            layout.gapTop = m_diff->gapBefore(line) * m_lineHeight;
            if (line + 1 == m_document->lineCount())
                layout.gapBottom = m_diff->gapAtEnd() * m_lineHeight;
        }
    }
    measureRows(layout);
    applyBlock(layout);
    return layout;
}

// ---------------------------------------------------------------- boxes and tables

void EditorView::setLanguageFormats(std::function<FormatPlugin *(const QString &language)> resolve)
{
    m_languageFormats = std::move(resolve);
    m_languageHighlighters.clear();
    m_structure->setLanguageFormats(m_languageFormats); // embedded languages
    invalidateLayouts();
    viewport()->update();
}

SyntaxHighlighter *EditorView::languageHighlighter(const QString &language) const
{
    if (language.isEmpty() || !m_languageFormats)
        return nullptr;
    auto it = m_languageHighlighters.find(language);
    if (it == m_languageHighlighters.end()) {
        FormatPlugin *format = m_languageFormats(language);
        it = m_languageHighlighters.emplace(language, std::unique_ptr<SyntaxHighlighter>(format ? format->createHighlighter() : nullptr)).first;
    }
    return it->second.get();
}

const BlockDecoration *EditorView::blockAt(qint64 offset) const
{
    if (!rendering())
        return nullptr;
    const auto tree = m_structure->tree();
    if (!tree)
        return nullptr;
    // While analysing again: the last tree's blocks, moved with the edits since.
    const std::vector<BlockDecoration> &blocks = m_structure->isPending() && m_blocksMoved ? m_movedBlocks : tree->blocks;
    if (blocks.empty())
        return nullptr;
    auto it = std::upper_bound(blocks.begin(), blocks.end(), offset,
                               [](qint64 value, const BlockDecoration &block) { return value < block.start; });
    if (it == blocks.begin())
        return nullptr;
    --it;
    return offset <= it->end ? &*it : nullptr;
}

bool EditorView::blockRevealed(const BlockDecoration &block) const
{
    if (!showsMarkupAtCaret())
        return false;
    if (m_caret >= block.start && m_caret <= block.end)
        return true;
    return hasSelection() && selectionStart() <= block.end && selectionEnd() >= block.start;
}

QColor EditorView::blockColor(const QColor &color) const
{
    // The boxes of formats (Markdown code, quotes, tables, alerts) have colors made for a light
    // page, like GitHub's; the text on them has the theme's color. On a dark theme a light box
    // color becomes a dark one of the same hue, as far above the background as it was below
    // white; pale tints lose most of their saturation, strong colors (borders) keep it.
    const int page = m_theme.background.lightness();
    if (!color.isValid() || page >= 128 || color.lightness() < 128)
        return color;
    const QColor hsl = color.toHsl();
    const int distance = 255 - hsl.lightness();
    const int lightness = std::min(255, page + distance + 8);
    const int saturation = distance > 60 ? hsl.hslSaturation() : hsl.hslSaturation() / 3;
    return QColor::fromHsl(std::max(0, hsl.hslHue()), saturation, lightness, color.alpha());
}

void EditorView::applyBlock(LineLayout &layout) const
{
    const BlockDecoration *block = blockAt(layout.start);
    if (!block)
        return;
    layout.caretShaped = true;
    const bool revealed = blockRevealed(*block);
    if (block->kind == BlockDecoration::Kind::Table && revealed)
        return; // edited as text
    if (block->kind == BlockDecoration::Kind::Columns) {
        // CSV: only the line with the caret (or the selection) is shown as written; a field
        // with a line break leaves its lines as they are.
        const bool caretHere = showsMarkupAtCaret() && ((m_caret >= layout.start && m_caret <= layout.contentEnd)
                                               || (hasSelection() && selectionStart() <= layout.contentEnd && selectionEnd() >= layout.start));
        bool open = false;
        if (caretHere || block->language.size() != 1)
            return;
        csv::splitLine(layout.bytes, char(block->language[0].unicode()), &open);
        if (open || layout.bytes.count('"') % 2 != 0)
            return;
    }
    layout.block = int(block->kind);
    layout.blockFirst = layout.start == block->start;
    layout.blockLast = layout.contentEnd >= block->end;
    layout.blockBackground = blockColor(block->background);
    layout.blockBorder = blockColor(block->border);
    layout.tableHeaderBackground = blockColor(block->headerBackground);
    const qreal pad = block->padding;
    const int count = int(layout.units.size());
    const auto conceal = [&](int unit) {
        if (layout.concealed.empty())
            layout.concealed.assign(size_t(count), 0);
        layout.concealed[size_t(unit)] = 1;
        layout.advance[size_t(unit)] = 0;
    };
    const auto singleRow = [&](int height, qreal baseline) {
        layout.rowStarts = {0};
        layout.rowIndents = {0};
        layout.rowHeights = {height};
        layout.rowBaselines = {baseline};
    };
    const auto shift = [&](qreal by) {
        for (qreal &x : layout.rowIndents)
            x += by;
        for (qreal &x : layout.x)
            x += by;
    };
    const auto grow = [&](int row, qreal above, qreal below) {
        if (layout.rowHeights.empty()) {
            layout.rowHeights.assign(size_t(layout.rowCount()), m_lineHeight);
            layout.rowBaselines.assign(size_t(layout.rowCount()), m_ascent);
        }
        layout.rowHeights[size_t(row)] += int(std::ceil(above + below));
        layout.rowBaselines[size_t(row)] += above;
    };

    switch (block->kind) {
    case BlockDecoration::Kind::Columns: {
        // The fields sit in their columns; separators and enclosing quotes are hidden.
        const char separator = char(block->language[0].unicode());
        const qreal cellPad = std::round(m_spaceWidth * 0.6);
        layout.tableHeader = layout.blockFirst && csvHeaderShown();
        layout.tableHeaderBackground = m_theme.gutterBackground;
        layout.blockBorder = m_theme.foldPlaceholder;
        std::vector<quint8> inCell(size_t(count), 0);
        const auto unitAt = [&](qsizetype byte) {
            return int(std::lower_bound(layout.units.begin(), layout.units.end(), qint32(byte),
                                        [](const DisplayUnit &u, qint32 value) { return u.byteOffset < value; })
                       - layout.units.begin());
        };
        const std::vector<csv::Field> fields = csv::splitLine(layout.bytes, separator);
        qreal x = 0;
        layout.tableColumns.push_back(x);
        for (size_t c = 0; c < std::max(fields.size(), block->columns.size()); ++c) {
            const int columnChars = c < block->columns.size() ? block->columns[c] : 8;
            const qreal width = columnChars * m_spaceWidth + 2 * cellPad;
            if (c < fields.size()) {
                qsizetype from = fields[c].start;
                qsizetype to = fields[c].start + fields[c].length;
                if (to > from && layout.bytes[to - 1] == '\r')
                    --to;
                if (fields[c].quoted && to - from >= 2 && layout.bytes[to - 1] == '"') {
                    ++from;
                    --to;
                }
                const int a = unitAt(from);
                const int b = unitAt(to);
                qreal content = 0;
                for (int k = a; k < b; ++k)
                    content += layout.advance[size_t(k)];
                const quint8 align = c < block->alignments.size() ? block->alignments[c] : 0;
                qreal cx = x + cellPad + (align == 2 ? std::max<qreal>(0, width - 2 * cellPad - content) : 0);
                const qreal limit = x + width - cellPad;
                // "" inside a quoted field is one quote: the second is hidden.
                std::vector<quint8> doubled(size_t(std::max(0, b - a)), 0);
                if (fields[c].quoted)
                    for (int k = a; k + 1 < b; ++k)
                        if (layout.units[size_t(k)].codePoint == '"' && layout.units[size_t(k + 1)].codePoint == '"') {
                            doubled[size_t(k + 1 - a)] = 1;
                            content -= layout.advance[size_t(k + 1)];
                            ++k;
                        }
                if (align == 2) // right-aligned again without the hidden quotes
                    cx = x + cellPad + std::max<qreal>(0, width - 2 * cellPad - content);
                for (int k = a; k < b; ++k) {
                    if (doubled[size_t(k - a)])
                        continue;
                    if (cx + layout.advance[size_t(k)] > limit + 0.5)
                        break; // longer than the column (at most 80 characters): the rest is hidden
                    inCell[size_t(k)] = 1;
                    layout.x[size_t(k)] = cx;
                    cx += layout.advance[size_t(k)];
                    if (layout.tableHeader) {
                        if (layout.styles.empty())
                            layout.styles.assign(size_t(count), 0);
                        layout.styles[size_t(k)] |= StyleBold;
                    }
                }
            }
            x += width;
            layout.tableColumns.push_back(x);
        }
        qreal last = 0;
        for (int k = 0; k < count; ++k) {
            if (inCell[size_t(k)]) {
                last = layout.x[size_t(k)] + layout.advance[size_t(k)];
            } else {
                conceal(k);
                layout.x[size_t(k)] = last; // hidden units sit at the end of the cell before
            }
        }
        singleRow(m_lineHeight, m_ascent);
        return;
    }
    case BlockDecoration::Kind::Code: {
        // The fence lines become the box's top and bottom (unless the block is edited).
        QByteArray trimmed = layout.bytes.trimmed();
        const bool fence = (layout.blockFirst || layout.blockLast) && (trimmed.startsWith("```") || trimmed.startsWith("~~~"));
        if (fence && !revealed) {
            for (int i = 0; i < count; ++i)
                conceal(i);
            singleRow(std::max(2, int(pad)), 0);
            return;
        }
        // The box is the background: no background of inline code on every character.
        for (quint8 &style : layout.styles)
            style &= quint8(~StyleCode);
        shift(pad);
        return;
    }
    case BlockDecoration::Kind::Quote: {
        // "> " is drawn as the box (unless this line holds the caret).
        const bool caretHere = showsMarkupAtCaret() && contains(layout, m_caret);
        if (!caretHere) {
            int i = 0;
            while (i < count && layout.units[size_t(i)].codePoint == ' ')
                ++i;
            qreal removed = 0;
            if (i < count && layout.units[size_t(i)].codePoint == '>') {
                int last = i + 1;
                if (last < count && layout.units[size_t(last)].codePoint == ' ')
                    ++last;
                for (int k = 0; k < last; ++k) {
                    removed += layout.advance[size_t(k)];
                    conceal(k);
                }
                for (int k = last; k < layout.rowEnd(0); ++k)
                    layout.x[size_t(k)] -= removed;
            }
        }
        shift(pad + 4);
        if (layout.blockFirst)
            grow(0, pad / 2, 0);
        if (layout.blockLast)
            grow(layout.rowCount() - 1, 0, pad / 2);
        return;
    }
    case BlockDecoration::Kind::Table: {
        const QByteArray trimmed = layout.bytes.trimmed();
        // The separator row (|---|:---:|) is the line under the header.
        if (!layout.blockFirst && layout.start > block->start && trimmed.contains('-')
            && std::all_of(trimmed.begin(), trimmed.end(), [](char c) { return c == '|' || c == '-' || c == ':' || c == ' '; })) {
            layout.tableSeparator = true;
            for (int i = 0; i < count; ++i)
                conceal(i);
            singleRow(1, 0);
        } else {
            // The cells: the units between the pipes (not escaped, not in code spans).
            std::vector<std::pair<int, int>> cells; // [first, end) units, trimmed
            int i = 0;
            while (i < count && layout.units[size_t(i)].codePoint == ' ')
                ++i;
            if (i < count && layout.units[size_t(i)].codePoint == '|')
                ++i;
            int cellStart = i;
            bool code = false;
            for (int k = i; k <= count; ++k) {
                const bool atEnd = k == count;
                const char32_t c = atEnd ? 0 : layout.units[size_t(k)].codePoint;
                if (c == '`')
                    code = !code;
                if (c == '\\') {
                    ++k;
                    continue;
                }
                if (atEnd || (c == '|' && !code)) {
                    int a = cellStart;
                    int b = k;
                    while (a < b && layout.units[size_t(a)].codePoint == ' ')
                        ++a;
                    while (b > a && layout.units[size_t(b - 1)].codePoint == ' ')
                        --b;
                    if (!(atEnd && cellStart == k && !cells.empty()))
                        cells.emplace_back(a, b);
                    cellStart = k + 1;
                }
            }
            // Everything outside the cells' text is hidden; the cells sit in their columns.
            std::vector<quint8> inCell(size_t(count), 0);
            for (const auto &[a, b] : cells)
                for (int k = a; k < b; ++k)
                    inCell[size_t(k)] = 1;
            for (int k = 0; k < count; ++k)
                if (!inCell[size_t(k)])
                    conceal(k);
            qreal x = 0;
            layout.tableColumns.push_back(x);
            for (size_t c = 0; c < block->columns.size(); ++c) {
                const qreal width = block->columns[c] * m_spaceWidth + 2 * pad;
                if (c < cells.size()) {
                    const auto [a, b] = cells[c];
                    qreal content = 0;
                    for (int k = a; k < b; ++k)
                        content += layout.advance[size_t(k)];
                    const quint8 align = c < block->alignments.size() ? block->alignments[c] : 0;
                    qreal cx = x + pad + (align == 1 ? (width - 2 * pad - content) / 2 : align == 2 ? width - 2 * pad - content : 0);
                    for (int k = a; k < b; ++k) {
                        layout.x[size_t(k)] = cx;
                        cx += layout.advance[size_t(k)];
                    }
                }
                x += width;
                layout.tableColumns.push_back(x);
            }
            // Hidden units sit at the start of the next cell (caret positions stay in order).
            qreal last = 0;
            for (int k = 0; k < count; ++k) {
                if (inCell[size_t(k)])
                    last = layout.x[size_t(k)] + layout.advance[size_t(k)];
                else
                    layout.x[size_t(k)] = last;
            }
            singleRow(m_lineHeight + int(std::ceil(pad)), m_ascent + pad / 2);
            layout.tableHeader = layout.blockFirst;
        }
        return;
    }
    }
}

void EditorView::paintBlockDecoration(QPainter &painter, const LineLayout &layout, int row, qreal originX, int y, int width) const
{
    if (layout.block < 0)
        return;
    const int height = rowHeight(layout, row);
    const bool top = layout.blockFirst && row == 0;
    const bool bottom = layout.blockLast && row == layout.rowCount() - 1;
    painter.save();
    if (layout.block == int(BlockDecoration::Kind::Table) || layout.block == int(BlockDecoration::Kind::Columns)) {
        const std::vector<qreal> &columns = layout.tableColumns;
        if (layout.tableSeparator || columns.size() < 2) {
            painter.restore();
            return; // the header's bottom line is drawn with the next row's top
        }
        const qreal left = originX + columns.front();
        const qreal right = originX + columns.back();
        if (layout.tableHeader && layout.tableHeaderBackground.isValid())
            painter.fillRect(QRectF(left, y, right - left, height), layout.tableHeaderBackground);
        if (layout.blockBorder.isValid()) {
            painter.setPen(QPen(layout.blockBorder, 1));
            for (const qreal x : columns)
                painter.drawLine(QPointF(originX + x, y), QPointF(originX + x, y + height));
            painter.drawLine(QPointF(left, y), QPointF(right, y));
            if (bottom)
                painter.drawLine(QPointF(left, y + height - 1), QPointF(right, y + height - 1));
        }
        painter.restore();
        return;
    }
    // Code and quotes: a box across the text area.
    const qreal left = originX + 2;
    const QRectF box(left, y, width - left - 8, height);
    if (layout.blockBackground.isValid())
        painter.fillRect(box, layout.blockBackground);
    if (layout.blockBorder.isValid()) {
        painter.setPen(QPen(layout.blockBorder, 1));
        painter.drawLine(box.topLeft(), box.bottomLeft());
        painter.drawLine(box.topRight(), box.bottomRight());
        if (top)
            painter.drawLine(box.topLeft(), box.topRight());
        if (bottom)
            painter.drawLine(QPointF(box.left(), box.bottom() - 1), QPointF(box.right(), box.bottom() - 1));
        if (layout.block == int(BlockDecoration::Kind::Quote))
            painter.fillRect(QRectF(box.left(), box.top(), 4, box.height()), layout.blockBorder); // the quote's bar
    }
    painter.restore();
}


void EditorView::applyRendering(LineLayout &layout, const std::vector<Token> &tokens, const LineFormat &lineFormat) const
{
    const size_t count = layout.units.size();
    const auto unitAt = [&](qsizetype byte) {
        return int(std::lower_bound(layout.units.begin(), layout.units.end(), qint32(byte),
                                    [](const DisplayUnit &u, qint32 value) { return u.byteOffset < value; })
                   - layout.units.begin());
    };
    // Code (a code block of the tree or a code span) is never rendered.
    const auto isCode = [&](int unit) { return !layout.styles.empty() && (layout.styles[size_t(unit)] & StyleCode); };
    const auto setSize = [&](int first, int last, quint8 level) {
        for (int i = first; i < last; ++i) {
            if (isCode(i))
                continue;
            if (layout.sizes.empty())
                layout.sizes.assign(count, 0);
            layout.sizes[size_t(i)] = level;
            layout.headingLevel = level;
        }
    };
    for (const Token &token : tokens) {
        if (token.heading > 0)
            setSize(unitAt(token.start), unitAt(token.start + token.length), token.heading);
    }
    layout.headingRule = layout.headingLevel > 0 && layout.headingLevel <= 2; // setext headings have their own line
    for (const StyledRange *range : m_structure->rangesIn(layout.start, layout.start + layout.bytes.size() + 1)) {
        if (range->heading > 0)
            setSize(unitAt(std::max<qint64>(0, range->start - layout.start)),
                    unitAt(std::min<qint64>(layout.bytes.size(), range->end - layout.start)), range->heading);
    }

    const bool code = isCode(int(std::min<size_t>(count - 1, size_t(unitAt(std::max<qsizetype>(0, lineFormat.markerEnd - 1))))));
    if (lineFormat.spacing > 0 && !code)
        layout.spacing = lineFormat.spacing * m_lineHeight;

    // The lines with the caret or the selection show their markup, so it can be edited. A
    // list marker stays drawn unless the caret or the selection is inside it.
    std::vector<InlineObject> objects;
    m_structure->format()->inlineObjects(layout.bytes, objects);
    if (!objects.empty() || std::any_of(layout.styles.begin(), layout.styles.end(), [](quint8 style) { return style & StyleConceal; }))
        layout.caretShaped = true;
    qsizetype renderTo = layout.bytes.size(); // markup before this byte is rendered
    const bool selected = showsMarkupAtCaret() && hasSelection() && selectionStart() <= layout.contentEnd && selectionEnd() >= layout.start;
    if ((showsMarkupAtCaret() && contains(layout, m_caret)) || selected) {
        const qint64 markerEnd = layout.start + lineFormat.markerEnd;
        const bool inMarker = (contains(layout, m_caret) && m_caret < markerEnd)
                              || (hasSelection() && selectionStart() < markerEnd && selectionEnd() > layout.start);
        if (lineFormat.markerEnd <= 0 || code || inMarker)
            return;
        renderTo = lineFormat.markerEnd;
    }
    const int renderUnits = unitAt(renderTo);

    if (!layout.styles.empty()) {
        for (size_t i = 0; i < size_t(renderUnits); ++i) {
            if (layout.styles[i] & StyleConceal) {
                if (layout.concealed.empty())
                    layout.concealed.assign(count, 0);
                layout.concealed[i] = 1;
            }
        }
    }
    for (InlineObject &object : objects) {
        const int first = unitAt(object.start);
        const int last = unitAt(object.start + object.length);
        if (first >= last || first >= int(count) || isCode(first) || last > renderUnits)
            continue;
        if ((object.kind == InlineObject::Kind::Bullet || object.kind == InlineObject::Kind::Checkbox) && last < int(count))
            layout.gapAfter.push_back(last); // more room between the marker and the text
        if (layout.concealed.empty())
            layout.concealed.assign(count, 0);
        LayoutObject placed;
        placed.offset = layout.start + object.start;
        placed.first = first;
        placed.last = last;
        if (object.kind == InlineObject::Kind::Image || object.kind == InlineObject::Kind::Contents
            || object.kind == InlineObject::Kind::Text) {
            layout.concealed[size_t(first)] = 2;
            for (int i = first + 1; i < last; ++i)
                layout.concealed[size_t(i)] = 1;
            if (object.kind == InlineObject::Kind::Contents)
                placed.entries = contentsEntries();
            else if (object.kind == InlineObject::Kind::Image && QUrl(object.source).scheme().size() <= 1) { // a local file (not http:, data:, ...)
                // Not from another computer (\\server\x.png): reading it would hand the user's
                // Windows sign-in to that server, just by showing the file.
                const QString path = resolvePath(object.source);
                if (mayReadBySelf(path, m_document->filePath()))
                    placed.path = path;
            }
        } else {
            for (int i = first; i < last; ++i)
                layout.concealed[size_t(i)] = 3;
        }
        placed.object = std::move(object);
        layout.objects.push_back(std::move(placed));
    }
}

void EditorView::measureRows(LineLayout &layout) const
{
    if (layout.sizes.empty() && layout.objects.empty() && layout.spacing <= 0 && layout.gapTop == 0 && layout.gapBottom == 0)
        return;
    const qreal descent = m_lineHeight - m_ascent;
    const int rows = layout.rowCount();
    std::vector<int> heights(size_t(rows), m_lineHeight);
    std::vector<qreal> baselines(size_t(rows), m_ascent);
    bool varies = false;
    for (int row = 0; row < rows; ++row) {
        qreal scale = 1;
        qreal image = 0;
        for (int i = layout.rowBegin(row); i < layout.rowEnd(row); ++i) {
            if (!layout.sizes.empty() && layout.sizes[size_t(i)] > 0)
                scale = std::max(scale, headingScale(layout.sizes[size_t(i)]));
            if (!layout.concealed.empty() && layout.concealed[size_t(i)] == 2) {
                for (const LayoutObject &object : layout.objects) {
                    if (object.first == i)
                        image = std::max(image, object.size.height());
                }
            }
        }
        // Space above a heading, a rule under levels 1 and 2, a margin around images.
        const qreal above = (row == 0 && layout.headingLevel > 0 ? m_lineHeight * (layout.headingLevel <= 2 ? 0.5 : 0.3) : 0)
                            + (row == 0 ? layout.spacing + layout.gapTop : 0);
        const qreal below = (image > 0 ? 3 : row + 1 == rows && layout.headingRule ? 5 : 0)
                            + (row + 1 == rows ? layout.spacing + layout.gapBottom : 0);
        const int height = std::max(m_lineHeight, int(std::ceil(std::max(above + m_lineHeight * scale + below, image + 6))));
        heights[size_t(row)] = height;
        baselines[size_t(row)] = height - below - descent * scale;
        varies = varies || height != m_lineHeight || baselines[size_t(row)] != m_ascent;
    }
    if (varies) {
        layout.rowHeights = std::move(heights);
        layout.rowBaselines = std::move(baselines);
    }
}

QString EditorView::resolvePath(const QString &target) const
{
    QString path = target.section(QLatin1Char('#'), 0, 0);
    if (path.startsWith(QStringLiteral("file:")))
        path = QUrl(path).toLocalFile();
    else
        path = QUrl::fromPercentEncoding(path.toUtf8()); // "my%20image.png"
    if (QFileInfo(path).isRelative() && !m_document->filePath().isEmpty())
        path = QFileInfo(m_document->filePath()).dir().filePath(path);
    return QDir::cleanPath(path);
}

QSizeF EditorView::imageSize(const LayoutObject &object, qreal available) const
{
    available = std::max<qreal>(48, available - 4);
    const qreal zoom = m_zoomPercent / 100.0;
    qreal width = object.object.width * zoom;
    qreal height = object.object.height * zoom;
    QSizeF natural;
    if (!object.path.isEmpty()) {
        const ImageCache::Entry &entry = ImageCache::instance().lookup(object.path);
        if (entry.state == ImageCache::State::Ready)
            natural = QSizeF(entry.naturalSize);
    }
    if (natural.isValid() && natural.width() > 0 && natural.height() > 0) {
        const qreal ratio = natural.height() / natural.width();
        if (width <= 0 && height <= 0) {
            width = natural.width() * zoom;
            height = natural.height() * zoom;
        } else if (height <= 0) {
            height = width * ratio;
        } else if (width <= 0) {
            width = height / ratio;
        }
    } else { // loading, not found or from the web: a box with the alternative text
        const QString label = object.object.text.isEmpty() ? QFileInfo(object.object.source).fileName() : object.object.text;
        if (width <= 0)
            width = QFontMetricsF(font()).horizontalAdvance(label) + m_lineHeight + 16;
        if (height <= 0)
            height = m_lineHeight + 6;
    }
    if (m_resizeImage >= 0 && object.offset == m_resizeImage) { // being resized with the mouse
        width = m_resizeWidth;
        height = width * m_resizeRatio;
    }
    if (width > available) {
        height = height * available / width;
        width = available;
    }
    return {std::max<qreal>(width, 8), std::max<qreal>(height, 8)};
}

std::vector<EditorView::LayoutObject::Entry> EditorView::contentsEntries() const
{
    std::vector<LayoutObject::Entry> entries;
    const auto tree = m_structure->tree();
    if (!tree)
        return entries;
    static const QRegularExpression link(QStringLiteral("!?\\[([^\\]]*)\\]\\([^)]*\\)"));
    for (const StructureNode &node : tree->nodes) {
        if (node.kind != StructureNode::Kind::Section || node.nameStart < 0 || node.depth >= 4)
            continue;
        QString text = decodeToString(m_document->read(node.nameStart, node.nameLength), m_document->textEncoding());
        text.replace(link, QStringLiteral("\\1"));
        text.remove(QStringLiteral("**")).remove(QStringLiteral("__")).remove(QLatin1Char('`'));
        entries.push_back({node.start, node.depth, text.trimmed()});
    }
    return entries;
}

QSizeF EditorView::contentsSize(const LayoutObject &object, qreal available) const
{
    const QFontMetricsF metrics(font());
    qreal width = metrics.horizontalAdvance(tr("No headings"));
    for (const LayoutObject::Entry &entry : object.entries)
        width = std::max(width, entry.depth * m_lineHeight * 1.2 + metrics.horizontalAdvance(entry.text));
    const int rows = std::max<int>(1, int(object.entries.size()));
    return {std::min(std::max<qreal>(available - 4, 48), width + 24), qreal(rows * m_lineHeight + 12)};
}

int EditorView::contentsEntryAt(const LayoutObject &object, const QRectF &rect, const QPointF &point, int lineHeight)
{
    if (!rect.contains(point) || lineHeight <= 0)
        return -1;
    const int index = int(std::floor((point.y() - rect.top() - 6) / lineHeight));
    return index >= 0 && index < int(object.entries.size()) ? index : -1;
}

quint8 EditorView::displayedStyleAt(qint64 offset) const
{
    const qint64 line = m_document->lineOfOffset(offset);
    if (line < 0)
        return 0;
    const LineLayout layout = layoutLine(line);
    for (size_t i = 0; i < layout.units.size(); ++i) {
        if (layout.start + layout.units[i].byteOffset == offset)
            return layout.styles.empty() ? 0 : layout.styles[i];
    }
    return 0;
}

QString EditorView::displayedLineText(qint64 line) const
{
    const LineLayout layout = layoutLine(line);
    QString text;
    for (size_t i = 0; i < layout.units.size(); ++i) {
        const DisplayUnit &unit = layout.units[i];
        const quint8 hidden = layout.hidden.empty() ? 0 : layout.hidden[i];
        if (const quint8 concealed = layout.concealed.empty() ? 0 : layout.concealed[i]) {
            for (const LayoutObject &object : layout.objects) {
                if (object.first != int(i))
                    continue;
                switch (object.object.kind) {
                case InlineObject::Kind::Image:
                    text += QStringLiteral("[image]");
                    break;
                case InlineObject::Kind::Checkbox:
                    text += object.object.checked ? QStringLiteral("☑") : QStringLiteral("☐");
                    break;
                case InlineObject::Kind::Bullet:
                    text += QStringLiteral("•");
                    break;
                case InlineObject::Kind::Rule:
                    text += QStringLiteral("―");
                    break;
                case InlineObject::Kind::Contents:
                    text += QStringLiteral("[contents]");
                    break;
                case InlineObject::Kind::Text:
                    text += object.object.text;
                    break;
                }
            }
            continue;
        }
        if (hidden == 1)
            text += QLatin1Char('*');
        else if (hidden == 2)
            text += QChar(0x2588);
        else if (unit.kind == DisplayUnit::Kind::Text)
            appendCodePoint(text, unit.codePoint);
        else if (unit.kind == DisplayUnit::Kind::Tab)
            text += QLatin1Char('\t');
        else
            text += QLatin1Char('[') + unitLabel(unit) + QLatin1Char(']');
    }
    return text;
}

int EditorView::rowHeightOfLine(qint64 line, int row) const
{
    const LineLayout layout = layoutLine(line);
    return rowHeight(layout, std::clamp(row, 0, layout.rowCount() - 1));
}

TokenKind EditorView::tokenKindAt(qint64 offset) const
{
    const LineLayout layout = layoutAt(offset);
    for (size_t i = 0; i < layout.units.size() && i < layout.colors.size(); ++i) {
        if (layout.start + layout.units[i].byteOffset < offset)
            continue;
        const quint8 code = layout.colors[i];
        if (code >= kBracketColor)
            return TokenKind::Bracket;
        return code == 0 ? TokenKind::Plain : TokenKind(code - 1);
    }
    return TokenKind::Plain;
}

qreal EditorView::rowIndentOfLine(qint64 line, int row) const
{
    const LineLayout layout = layoutLine(line);
    return layout.rowIndent(std::clamp(row, 0, layout.rowCount() - 1));
}

bool EditorView::formatting() const
{
    return m_settings.autoFormat && m_highlighter && m_structure->format();
}

int EditorView::rowCountOfLine(qint64 line) const
{
    if (!rowsVary())
        return 1;
    return layoutLine(line).rowCount();
}

QStringList EditorView::rowsOfLine(qint64 line) const
{
    const LineLayout &layout = layoutLine(line);
    QStringList rows;
    for (int row = 0; row < layout.rowCount(); ++row) {
        const int begin = layout.rowBegin(row);
        const int end = layout.rowEnd(row);
        const qint32 from = begin < int(layout.units.size()) ? layout.units[size_t(begin)].byteOffset : qint32(layout.bytes.size());
        const qint32 to = end < int(layout.units.size()) ? layout.units[size_t(end)].byteOffset : qint32(layout.bytes.size());
        rows << QStringLiteral("%1:%2").arg(qRound(row < int(layout.rowIndents.size()) ? layout.rowIndent(row) : 0.0)).arg(QString::fromUtf8(layout.bytes.sliced(from, to - from)).trimmed());
    }
    return rows;
}

int EditorView::unitIndexAt(const LineLayout &layout, qint64 offset)
{
    const qint64 relative = offset - layout.start;
    const auto it = std::lower_bound(layout.units.begin(), layout.units.end(), relative,
                                     [](const DisplayUnit &unit, qint64 value) { return unit.byteOffset < value; });
    return int(it - layout.units.begin());
}

int EditorView::snapToCharacter(const LineLayout &layout, int unitIndex, bool forward)
{
    const int count = int(layout.units.size());
    const auto inside = [&layout](int unit) { return layout.isJoined(unit) || layout.isFoldedAway(unit); };
    if (forward) {
        while (unitIndex < count && inside(unitIndex))
            ++unitIndex;
    } else {
        while (unitIndex > 0 && unitIndex < count && inside(unitIndex))
            --unitIndex;
    }
    return unitIndex;
}

void EditorView::markGraphemeClusters(LineLayout &layout) const
{
    // Only lines with characters that can combine need the (slower) boundary finder:
    // combining marks start at U+0300; ZWJ, variation selectors, emoji are above it.
    const bool needed = std::any_of(layout.units.begin(), layout.units.end(), [](const DisplayUnit &unit) {
        return unit.kind == DisplayUnit::Kind::Text && unit.codePoint >= 0x300;
    });
    if (!needed)
        return;
    QString text;
    std::vector<qsizetype> position(layout.units.size()); // where each unit starts in `text`
    for (size_t i = 0; i < layout.units.size(); ++i) {
        position[i] = text.size();
        const DisplayUnit &unit = layout.units[i];
        // Tabs, control characters and invalid bytes stand alone.
        appendCodePoint(text, unit.kind == DisplayUnit::Kind::Text ? unit.codePoint : U'￼');
    }
    std::vector<bool> boundary(size_t(text.size()) + 1, false);
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
    for (qsizetype at = 0; at >= 0; at = finder.toNextBoundary())
        boundary[size_t(at)] = true;
    layout.joined.assign(layout.units.size(), 0);
    bool any = false;
    const auto isRegionalIndicator = [&layout](size_t i) {
        const DisplayUnit &unit = layout.units[i];
        return unit.kind == DisplayUnit::Kind::Text && unit.codePoint >= 0x1F1E6 && unit.codePoint <= 0x1F1FF;
    };
    size_t indicatorRun = 0; // regional indicators in a row so far
    for (size_t i = 0; i < layout.units.size(); ++i) {
        indicatorRun = isRegionalIndicator(i) ? indicatorRun + 1 : 0;
        // Flags are pairs of regional indicators (Unicode rule GB12/GB13). Qt 6.8 splits
        // a flag that follows an emoji ZWJ sequence, so pairs are counted here.
        const bool joined = indicatorRun > 0 ? indicatorRun % 2 == 0 : i > 0 && !boundary[size_t(position[i])];
        if (joined) {
            layout.joined[i] = 1;
            any = true;
        }
    }
    if (!any)
        layout.joined.clear();
}

qreal EditorView::clusterAdvance(const LineLayout &layout, int first) const
{
    QString cluster;
    for (int i = first; i < int(layout.units.size()) && (i == first || layout.isJoined(i)); ++i)
        appendCodePoint(cluster, layout.units[size_t(i)].codePoint);
    auto it = m_clusterAdvanceCache.constFind(cluster);
    if (it == m_clusterAdvanceCache.cend())
        it = m_clusterAdvanceCache.insert(cluster, QFontMetricsF(font()).horizontalAdvance(cluster));
    return *it;
}

qint64 EditorView::boundaryOffset(const LineLayout &layout, int unitIndex)
{
    if (unitIndex < int(layout.units.size()))
        return layout.start + layout.units[size_t(unitIndex)].byteOffset;
    return layout.decodedEnd;
}

std::pair<int, qreal> EditorView::rowAndX(const LineLayout &layout, qint64 offset)
{
    const int index = unitIndexAt(layout, offset);
    if (index >= int(layout.units.size())) {
        const int last = layout.rowCount() - 1;
        return {last, layout.rowWidth(last)};
    }
    return {layout.rowOfUnit(index), layout.x[size_t(index)]};
}

qreal EditorView::xInRow(const LineLayout &layout, int row, qint64 offset)
{
    const int index = unitIndexAt(layout, offset);
    if (index <= layout.rowBegin(row))
        return layout.rowIndent(row);
    if (index >= layout.rowEnd(row))
        return layout.rowWidth(row);
    return layout.x[size_t(index)];
}

qint64 EditorView::offsetAtRowX(const LineLayout &layout, int row, qreal x)
{
    const int begin = layout.rowBegin(row);
    const int end = layout.rowEnd(row);
    if (begin >= end)
        return boundaryOffset(layout, begin);
    // Joined units sit at the end of their cluster with no width: step back to its first unit.
    const int index = snapToCharacter(
        layout, int(std::upper_bound(layout.x.begin() + begin, layout.x.begin() + end, x) - layout.x.begin()) - 1, false);
    if (index < begin)
        return boundaryOffset(layout, begin);
    const qreal middle = layout.x[size_t(index)] + layout.advance[size_t(index)] / 2;
    if (x < middle)
        return boundaryOffset(layout, index);
    // The end of a wrapped row is the start of the next one; stay in this row.
    const int after = snapToCharacter(layout, index + 1, true);
    if (after >= end && row + 1 < layout.rowCount())
        return boundaryOffset(layout, index);
    return boundaryOffset(layout, after);
}

qint64 EditorView::offsetAtPoint(const QPoint &point) const
{
    const auto [layout, row] = rowAtPoint(point);
    return offsetAtRowX(layout, row, point.x() - textOriginX());
}

QRect EditorView::annotationArea() const
{
    return m_annotationX < 0 ? QRect() : QRect(m_annotationX, 0, m_annotationWidth, viewport()->height());
}

QRect EditorView::bookmarkClickArea() const
{
    // Only the narrow column left of the line numbers: these and the change bar select lines.
    return QRect(0, 0, kBookmarkWidth, viewport()->height());
}

qint64 EditorView::lineAtPoint(const QPoint &point) const
{
    return m_document->lineOfOffset(rowAtPoint(point).first.start);
}

std::pair<EditorView::LineLayout, int> EditorView::rowAtPoint(const QPoint &point, int *rowTop) const
{
    LineLayout layout = layoutAt(m_topStart);
    int row = std::min(m_topRow, layout.rowCount() - 1);
    int top = -m_topPixel;
    for (int bottom = top + rowHeight(layout, row); point.y() >= bottom; bottom = top + rowHeight(layout, row)) {
        if (row + 1 < layout.rowCount()) {
            ++row;
        } else if (const qint64 next = nextLineStart(layout); next >= 0) {
            layout = layoutAt(next);
            row = 0;
        } else {
            break;
        }
        top = bottom;
    }
    if (rowTop)
        *rowTop = top;
    return {std::move(layout), row};
}

std::optional<std::pair<EditorView::LineLayout, EditorView::LayoutObject>>
EditorView::objectAtPoint(const QPoint &point, QRectF *rect) const
{
    if (!rendering() || point.x() < m_gutterWidth)
        return std::nullopt;
    int top = 0;
    auto [layout, row] = rowAtPoint(point, &top);
    const qreal originX = textOriginX();
    for (const LayoutObject &object : layout.objects) {
        if (layout.rowOfUnit(object.first) != row)
            continue;
        const qreal left = originX + layout.x[size_t(object.first)];
        QRectF area;
        switch (object.object.kind) {
        case InlineObject::Kind::Image:
        case InlineObject::Kind::Contents:
            area = QRectF(left + 2, top + rowHeight(layout, row) - 3 - object.size.height(), object.size.width(),
                          object.size.height());
            break;
        case InlineObject::Kind::Checkbox: {
            const int last = object.last - 1;
            area = QRectF(left, top, layout.x[size_t(last)] + layout.advance[size_t(last)] - layout.x[size_t(object.first)],
                          rowHeight(layout, row));
            break;
        }
        case InlineObject::Kind::Bullet:
        case InlineObject::Kind::Rule:
        case InlineObject::Kind::Text:
            continue;
        }
        if (area.adjusted(0, 0, 6, 6).contains(point)) { // a little extra for the resize handle
            if (rect)
                *rect = area;
            return std::make_pair(std::move(layout), object);
        }
    }
    return std::nullopt;
}

// ---------------------------------------------------------------- caret movement

qint64 EditorView::caretLine() const
{
    return m_document->lineOfOffset(m_caret);
}

qint64 EditorView::caretColumn() const
{
    const LineLayout layout = layoutAt(m_caret);
    const int index = unitIndexAt(layout, m_caret);
    int joined = 0;
    for (int i = 0; i < index && !layout.joined.empty(); ++i)
        joined += layout.isJoined(i);
    return index - joined + 1;
}

qint64 EditorView::previousBoundary(qint64 position) const
{
    const LineLayout layout = layoutAt(position);
    if (position <= layout.start)
        return layout.start > 0 ? layoutAt(layout.start - 1).decodedEnd : 0;
    return boundaryOffset(layout, snapToCharacter(layout, std::max(0, unitIndexAt(layout, position) - 1), false));
}

qint64 EditorView::nextBoundary(qint64 position) const
{
    const LineLayout layout = layoutAt(position);
    if (position >= layout.decodedEnd)
        return layout.hasEnding ? layout.next : position;
    return boundaryOffset(layout, snapToCharacter(layout, unitIndexAt(layout, position) + 1, true));
}

qint64 EditorView::wordBoundary(qint64 position, int direction) const
{
    const LineLayout layout = layoutAt(position);
    const auto &units = layout.units;
    const int count = int(units.size());
    int i = unitIndexAt(layout, position);
    if (direction > 0) {
        if (i >= count)
            return nextBoundary(position);
        const CharClass current = charClass(units[size_t(i)]);
        while (i < count && charClass(units[size_t(i)]) == current)
            ++i;
        while (i < count && charClass(units[size_t(i)]) == Space)
            ++i;
        return boundaryOffset(layout, snapToCharacter(layout, i, true));
    }
    if (i == 0)
        return previousBoundary(position);
    --i;
    while (i > 0 && charClass(units[size_t(i)]) == Space)
        --i;
    const CharClass current = charClass(units[size_t(i)]);
    while (i > 0 && charClass(units[size_t(i) - 1]) == current)
        --i;
    return boundaryOffset(layout, snapToCharacter(layout, i, false));
}

void EditorView::moveCaret(qint64 position, bool keepAnchor, bool keepDesiredX)
{
    clearInlineSuggestion();
    m_caret = std::clamp<qint64>(position, 0, m_document->size());
    if (!keepAnchor)
        m_anchor = m_caret;
    if (!keepDesiredX)
        m_desiredX = -1;
    m_document->breakUndoGroup();
    changeFolds([this] { return m_folds.unfoldContaining(caretLine()); }); // the caret is never hidden
    if (!m_inlineFolds.empty()) {
        const qint64 caret = m_caret;
        unfoldInline([caret](qint64 open, qint64 close) { return caret > open + 1 && caret <= close; });
    }
    ensureCaretVisible();
    restartBlinking();
    emit caretPositionChanged();
    viewport()->update();
    if (m_anchor == m_caret) // no selection (also setSelection(at, at))
        requestSchemaSuggestionOnEmptyLine();
}

void EditorView::requestSchemaSuggestionOnEmptyLine()
{
    if (!m_settings.ghostText || (!m_structure->schema() && !m_structure->xmlSchema()) || !m_extraCursors.empty())
        return;
    const LineLayout layout = layoutAt(m_caret);
    if (layout.contentEnd - layout.start > 512)
        return;
    const QByteArray line = m_document->read(layout.start, layout.contentEnd - layout.start);
    for (const char c : line)
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
            return; // only on an empty line: elsewhere moving the caret shows nothing new
    requestInlineSuggestion(true);
}

void EditorView::setSelection(qint64 anchor, qint64 caret)
{
    m_extraCursors.clear(); // a selection set from outside is one cursor
    m_anchor = std::clamp<qint64>(anchor, 0, m_document->size());
    moveCaret(caret, true);
}

QByteArray EditorView::selectedBytes(qint64 maxBytes) const
{
    const qint64 length = selectionEnd() - selectionStart();
    return length > maxBytes ? QByteArray() : m_document->read(selectionStart(), length);
}

bool EditorView::replaceSelectionAndSelect(const QByteArray &bytes)
{
    if (m_document->isReadOnly())
        return false;
    const qint64 start = selectionStart();
    m_document->breakUndoGroup();
    m_document->replace(start, selectionEnd() - start, bytes);
    m_document->breakUndoGroup();
    setSelection(start, start + bytes.size());
    return true;
}

void EditorView::moveVertically(qint64 rows, bool keepAnchor)
{
    LineLayout layout = layoutAt(m_caret);
    auto [row, x] = rowAndX(layout, m_caret);
    if (m_desiredX < 0)
        m_desiredX = x;
    for (qint64 step = std::abs(rows); step > 0; --step) {
        if (rows > 0) {
            if (row + 1 < layout.rowCount()) {
                ++row;
            } else if (const qint64 next = nextLineStart(layout); next >= 0) {
                layout = layoutAt(next);
                row = 0;
            } else {
                break;
            }
        } else {
            if (row > 0) {
                --row;
            } else if (const qint64 previous = previousLineStart(layout.start); previous >= 0) {
                layout = layoutAt(previous);
                row = layout.rowCount() - 1;
            } else {
                break;
            }
        }
    }
    moveCaret(offsetAtRowX(layout, row, m_desiredX), keepAnchor, true);
}

void EditorView::movePage(int direction, bool keepAnchor)
{
    const int rows = std::max(1, fullyVisibleRows() - 1); // one row stays visible for orientation
    scrollRows(direction * rows);
    moveVertically(direction * rows, keepAnchor);
}

void EditorView::setCaretAfterEdit(qint64 position)
{
    m_extraCursors.clear();
    clearInlineSuggestion();
    m_caret = m_anchor = std::clamp<qint64>(position, 0, m_document->size());
    m_desiredX = -1;
    changeFolds([this] { return m_folds.unfoldContaining(caretLine()); });
    ensureCaretVisible();
    restartBlinking();
    emit caretPositionChanged();
    viewport()->update();
}

void EditorView::ensureCaretVisible()
{
    const LineLayout layout = layoutAt(m_caret);
    const auto [row, x] = rowAndX(layout, m_caret);
    const int height = std::max(m_lineHeight, viewport()->height());

    if (layout.start < m_topStart || (layout.start == m_topStart && row < m_topRow)) {
        setTop(layout.start, row);
    } else {
        // Pixels from the top of the view down to the bottom of the caret row (counting
        // stops once it is off screen). Rows can differ in height (headings, images).
        qint64 distance = -m_topPixel; // the part of the top row scrolled out
        if (layout.start == m_topStart) {
            for (int r = m_topRow; r <= row; ++r)
                distance += rowHeight(layout, r);
        } else {
            LineLayout current = layoutAt(m_topStart);
            for (int r = std::min(m_topRow, current.rowCount() - 1); r < current.rowCount(); ++r)
                distance += rowHeight(current, r);
            for (qint64 next = nextLineStart(current); next >= 0 && next < layout.start && distance <= height;
                 next = nextLineStart(current)) {
                current = layoutAt(next);
                for (int r = 0; r < current.rowCount(); ++r)
                    distance += rowHeight(current, r);
            }
            for (int r = 0; r <= row; ++r)
                distance += rowHeight(layout, r);
        }
        if (distance > height) {
            // Put the caret row at the bottom of the view.
            qint64 topStart = layout.start;
            int topRow = row;
            int used = rowHeight(layout, row);
            LineLayout current = layout;
            for (;;) {
                if (topRow > 0) {
                    const int above = rowHeight(current, topRow - 1);
                    if (used + above > height)
                        break;
                    used += above;
                    --topRow;
                } else if (const qint64 previous = previousLineStart(topStart); previous >= 0) {
                    LineLayout before = layoutAt(previous);
                    const int above = rowHeight(before, before.rowCount() - 1);
                    if (used + above > height)
                        break;
                    used += above;
                    topStart = previous;
                    topRow = before.rowCount() - 1;
                    current = std::move(before);
                } else {
                    break;
                }
            }
            setTop(topStart, topRow);
        }
    }

    if (m_settings.wrapMode == WrapMode::WindowWidth)
        return;
    if (x > m_widestLine) {
        m_widestLine = x;
        updateScrollBars();
    }
    QScrollBar *horizontal = horizontalScrollBar();
    const qreal margin = 4 * m_spaceWidth;
    if (x < horizontal->value())
        horizontal->setValue(int(std::max<qreal>(0, x - margin)));
    else if (x > horizontal->value() + textAreaWidth() - m_spaceWidth)
        horizontal->setValue(int(x - textAreaWidth() + margin));
}

void EditorView::restartBlinking()
{
    m_caretVisible = true;
    const int interval = QGuiApplication::styleHints()->cursorFlashTime() / 2;
    if (interval > 0 && hasFocus() && m_settings.caretBlinking)
        m_blinkTimer.start(interval, this);
    else
        m_blinkTimer.stop();
}

// ---------------------------------------------------------------- editing

void EditorView::replaceSelection(const QByteArray &bytes)
{
    if (m_document->isReadOnly())
        return;
    const qint64 start = selectionStart();
    m_document->replace(start, selectionEnd() - start, bytes);
    setCaretAfterEdit(start + bytes.size());
}

void EditorView::replaceElsewhere(qint64 start, qint64 length, const QByteArray &bytes)
{
    if (m_document->isReadOnly())
        return;
    const auto keep = [&](qint64 &position) {
        if (position >= start + length)
            position += bytes.size() - length;
        else if (position > start)
            position = start;
    };
    keep(m_caret);
    keep(m_anchor);
    m_document->breakUndoGroup();
    m_document->replace(start, length, bytes);
    m_document->breakUndoGroup();
    emit caretPositionChanged();
    viewport()->update();
}

void EditorView::setOverwriteMode(bool overwrite)
{
    if (overwrite == m_overwrite)
        return;
    m_overwrite = overwrite;
    viewport()->update();
    emit overwriteModeChanged();
}

qint64 EditorView::overwrittenEnd(qint64 caret) const
{
    if (!m_overwrite || caret >= layoutAt(caret).decodedEnd)
        return caret;
    return nextBoundary(caret);
}

void EditorView::insertText(const QString &text)
{
    // One typed character (not a paste): the format may close brackets, step over them, ...
    const bool single = text.toUcs4().size() == 1;
    bool done = false;
    if (single && !hasSelection() && !m_document->isReadOnly()) {
        // Overwrite mode replaces the character after the caret (no Auto-Sign there).
        if (const qint64 end = overwrittenEnd(m_caret); end > m_caret) {
            const QByteArray bytes = m_document->encodeText(text);
            m_document->replace(m_caret, end - m_caret, bytes);
            setCaretAfterEdit(m_caret + bytes.size());
            done = true;
        }
    }
    if (!done && autoSignActive() && !hasSelection() && single) {
        QByteArray before, after, lineEnding, unit;
        const TypingContext context = typingContext(before, after, lineEnding, unit);
        const char32_t character = text.toUcs4().front();
        done = applyTyping(adjustTyping(formatAt(m_caret)->typed(character, context), TypingKey::Character, character, m_settings));
    }
    if (!done)
        replaceSelection(m_document->encodeText(text));
    // Suggestions open while typing with Auto-Sign, and follow the typing once open.
    if (single && ((autoSignActive() && m_settings.autoCompletion) || isCompletionVisible()))
        requestCompletions(isCompletionVisible() ? 0 : text.toUcs4().front());
    if (single && (autoSignActive() || (!m_structure->format() && ghostWanted() && !m_document->isReadOnly())))
        requestInlineSuggestion();
}

bool EditorView::ghostWanted() const
{
    return m_structure->format() || (m_inlineProviders && !m_inlineProviders->providers().empty());
}


void EditorView::showCompletions()
{
    requestCompletions(0);
}

bool EditorView::isCompletionVisible() const
{
    return m_completion && m_completion->isVisible();
}

void EditorView::requestCompletions(char32_t typed)
{
    if (!m_structure->format() || m_document->isReadOnly() || hasSelection()) {
        hideCompletions();
        return;
    }
    m_completionTyped = typed;
    m_completionCaret = m_caret;
    if (m_structure->isPending() || !m_structure->tree()) {
        // The tree is behind the text: analyze now and continue when it is there.
        m_completionWanted = true;
        m_structure->analyzeNow();
        return;
    }
    computeCompletions(typed);
}

void EditorView::computeCompletions(char32_t typed)
{
    const auto tree = m_structure->tree();
    if (!tree) {
        hideCompletions();
        return;
    }
    const LineLayout layout = layoutAt(m_caret);
    const QByteArray before = m_document->read(layout.start, m_caret - layout.start);
    const QByteArray after = m_document->read(m_caret, 4096);
    CompletionRequest request;
    request.tree = tree.get();
    request.container = m_structure->containerAt(m_caret);
    request.offset = m_caret;
    request.before = before;
    request.after = after;
    request.read = [this](qint64 offset, qint64 length) { return m_document->read(offset, length); };
    request.typed = typed;
    const QByteArray lineEnding = m_document->lineEndingBytes();
    const QByteArray unit = indentUnit();
    request.lineEnding = lineEnding;
    request.indentUnit = unit;
    // With a schema the format asks for its keys and values while it completes.
    FormatPlugin *format = formatAt(m_caret); // an embedded language's there
    const auto *hinted = static_cast<const HintedCompletion *>(format->extension(kHintedCompletionExtension));
    const std::optional<CompletionHints> hints = hinted ? schemaHints(tree) : std::nullopt;
    if (hints) {
        m_completions = hinted->complete(request, *hints);
    } else {
        m_completions = format->complete(request);
    }
    if (m_completions.items.empty()) {
        hideCompletions();
        return;
    }
    if (!m_completion) {
        m_completion = new CompletionPopup(this);
        connect(m_completion, &CompletionPopup::activated, this, &EditorView::acceptCompletion);
    }
    m_completion->setItems(m_completions.items);
    const QRect caret = inputMethodQuery(Qt::ImCursorRectangle).toRect();
    m_completion->move(viewport()->mapToGlobal(QPoint(caret.left(), caret.bottom() + 2)));
    m_completion->show();
    m_completion->raise();
    clearInlineSuggestion(); // the list and the grey preview do not show together
}

std::optional<CompletionHints> EditorView::schemaHints(const std::shared_ptr<const StructureTree> &tree) const
{
    const std::shared_ptr<const JsonSchema::Bundle> schema = m_structure->schema();
    const std::shared_ptr<const XmlSchema::Bundle> xmlSchema = m_structure->xmlSchema();
    if ((!schema && !xmlSchema) || !tree || m_document->size() > kMaxSchemaHintBytes)
        return std::nullopt;
    {
        auto cache = std::make_shared<QByteArray>(); // the text, read once when first asked
        const Document *document = m_document;
        const Encoding encoding = m_document->textEncoding();
        const StructureValues::Decode decode = [encoding](QByteArrayView bytes) { return decodeToString(bytes.toByteArray(), encoding); };
        return CompletionHints([=](int node, const QString &key) {
            if (cache->isNull())
                *cache = document->read(0, document->size());
            const QByteArray &text = *cache;
            std::vector<CompletionHint> out;
            if (xmlSchema) { // "" child elements, "<name" its attributes, "<name attribute" values
                std::vector<XmlSchema::Hint> found;
                CompletionHint::Kind kind = CompletionHint::Kind::Key;
                if (key.isEmpty()) {
                    found = XmlSchema::elementHints(*xmlSchema, *tree, text, node, decode);
                } else if (key.startsWith(QLatin1Char('<')) && !key.contains(QLatin1Char(' '))) {
                    found = XmlSchema::attributeHints(*xmlSchema, *tree, text, node, key.mid(1), decode);
                } else if (key.startsWith(QLatin1Char('<'))) {
                    found = XmlSchema::valueHints(*xmlSchema, *tree, text, node, key.mid(1).section(QLatin1Char(' '), 0, 0),
                                                  key.section(QLatin1Char(' '), 1), decode);
                    kind = CompletionHint::Kind::String;
                }
                for (const XmlSchema::Hint &hint : found)
                    out.push_back({kind, hint.name, hint.detail, hint.required});
                return out;
            }
            if (!schema)
                return out;
            if (key.isEmpty()) {
                for (const JsonSchema::KeyHint &hint : JsonSchema::keyHints(*schema, *tree, text, node, decode))
                    out.push_back({CompletionHint::Kind::Key, hint.name, hint.detail, hint.required});
            } else {
                for (const JsonSchema::ValueHint &hint : JsonSchema::valueHints(*schema, *tree, text, node, key, decode)) {
                    using Type = ValuePath::Literal::Type;
                    const CompletionHint::Kind kind = hint.value.type == Type::String ? CompletionHint::Kind::String
                                                      : hint.value.type == Type::Number ? CompletionHint::Kind::Number
                                                      : hint.value.type == Type::Bool   ? CompletionHint::Kind::Bool
                                                                                        : CompletionHint::Kind::Null;
                    out.push_back({kind, kind == CompletionHint::Kind::Null ? QStringLiteral("null") : hint.value.text, hint.detail, false});
                }
            }
            return out;
        });
    }
}

void EditorView::acceptCompletion(int index)
{
    if (index < 0 || index >= int(m_completions.items.size()))
        return;
    const CompletionItem item = m_completions.items[size_t(index)];
    const qint64 from = std::max<qint64>(0, m_caret - m_completions.replaceBefore);
    const qint64 to = std::min<qint64>(m_document->size(), m_caret + m_completions.replaceAfter);
    hideCompletions();
    m_document->breakUndoGroup();
    m_document->replace(from, to - from, item.text);
    m_document->breakUndoGroup();
    const qint64 caret = from + (item.caret >= 0 ? item.caret : item.text.size());
    setCaretAfterEdit(caret);
    if (item.selectLength > 0)
        setSelection(caret, caret + item.selectLength);
}

void EditorView::requestInlineSuggestion(bool schemaOnly)
{
    clearInlineSuggestion();
    if (!m_settings.ghostText || !ghostWanted() || m_document->isReadOnly() || hasSelection() || isCompletionVisible())
        return;
    m_ghostSchemaOnly = schemaOnly;
    m_ghostOffset = m_caret;
    ++m_ghostRequest;
    if (m_structure->format() && (m_structure->isPending() || !m_structure->tree())) {
        m_ghostWanted = true; // continue when the tree matches the text
        m_structure->analyzeNow();
        return;
    }
    computeInlineSuggestion();
}

void EditorView::computeInlineSuggestion()
{
    if (isCompletionVisible() || m_caret != m_ghostOffset)
        return;
    const LineLayout layout = layoutAt(m_caret);
    const QByteArray before = m_document->read(layout.start, m_caret - layout.start);
    const QByteArray after = m_document->read(m_caret, 4096);
    if (const auto tree = m_structure->format() ? m_structure->tree() : nullptr) {
        CompletionRequest request;
        request.tree = tree.get();
        request.container = m_structure->containerAt(m_caret);
        request.offset = m_caret;
        request.before = before;
        request.after = after;
        request.read = [this](qint64 offset, qint64 length) { return m_document->read(offset, length); };
        const QByteArray lineEnding = m_document->lineEndingBytes();
        const QByteArray unit = indentUnit();
        request.lineEnding = lineEnding;
        request.indentUnit = unit;
        // With a schema first what it says (the next required key, a name completed).
        FormatPlugin *format = formatAt(m_caret); // an embedded language's there
        if (const auto *hinted = static_cast<const HintedInlineSuggestion *>(format->extension(kHintedInlineSuggestionExtension))) {
            if (const auto hints = schemaHints(tree)) {
                if (const auto suggestion = hinted->suggestInline(request, *hints)) {
                    offerInlineSuggestion(suggestion->text, suggestion->replaceAfter, suggestion->caret, suggestion->display,
                                          QStringLiteral("schema"));
                    return;
                }
            }
        }
        if (m_ghostSchemaOnly)
            return;
        if (const auto suggestion = format->suggestInline(request)) {
            offerInlineSuggestion(suggestion->text, suggestion->replaceAfter, suggestion->caret, suggestion->display,
                                  QStringLiteral("format"));
            return;
        }
    }
    // The format has nothing (or there is none): ask the plugins (they answer later).
    if (m_ghostSchemaOnly || !m_inlineProviders || m_inlineProviders->providers().empty())
        return;
    const InlineRequest request = inlineContext();
    const QPointer<EditorView> self(this);
    const quint64 id = m_ghostRequest;
    const qint64 caret = m_caret;
    for (InlineSuggestionProvider *provider : m_inlineProviders->providers()) {
        provider->suggest(request, [self, id, caret, source = m_inlineProviders->sourceOf(provider)](const QString &text) {
            // Too late if the user went on typing or moved the caret; the first answer wins.
            if (!self || self->m_ghostRequest != id || self->m_caret != caret || text.isEmpty()
                || !self->m_ghost.isEmpty() || self->m_ghostOffered)
                return;
            self->offerInlineSuggestion(self->m_document->encodeText(text), 0, -1, {}, source);
        });
    }
}

InlineRequest EditorView::inlineContext() const
{
    InlineRequest request;
    request.id = m_ghostRequest;
    request.fileName = m_document->filePath();
    request.formatId = m_structure->format() ? m_structure->format()->formatId() : QString();
    const qint64 from = std::max<qint64>(0, m_caret - 8192);
    request.before = decodeToString(m_document->read(from, m_caret - from), m_document->textEncoding());
    request.after = decodeToString(m_document->read(m_caret, 4096), m_document->textEncoding());
    return request;
}

void EditorView::offerInlineSuggestion(const QByteArray &text, qsizetype replaceAfter, qsizetype caret, const QString &display,
                                       const QString &source)
{
    const std::vector<InlineSuggestionFilter *> filters = m_inlineProviders ? m_inlineProviders->filters()
                                                                            : std::vector<InlineSuggestionFilter *>{};
    if (filters.empty()) {
        setInlineSuggestion(text, replaceAfter, caret, display);
        return;
    }
    // The filters one after another; each may answer later.
    m_ghostOffered = true; // other providers' answers wait no longer
    struct Step
    {
        QPointer<EditorView> view;
        std::vector<InlineSuggestionFilter *> filters;
        InlineRequest context;
        QString source;
        QString original;
        qsizetype replaceAfter;
        qsizetype caret;
        QString display;
        quint64 id;
        qint64 at;
    };
    auto step = std::make_shared<Step>(Step{this, filters, inlineContext(), source, decodeToString(text, m_document->textEncoding()),
                                            replaceAfter, caret, display, m_ghostRequest, m_caret});
    auto next = std::make_shared<std::function<void(size_t, QString)>>();
    *next = [step, weak = std::weak_ptr<std::function<void(size_t, QString)>>(next)](size_t index, QString current) {
        EditorView *view = step->view;
        if (!view || view->m_ghostRequest != step->id || view->m_caret != step->at)
            return; // outdated
        if (index == step->filters.size()) {
            const bool same = current == step->original;
            view->setInlineSuggestion(view->m_document->encodeText(current), same ? step->replaceAfter : 0, same ? step->caret : -1,
                                      same ? step->display : QString());
            return;
        }
        InlineSuggestionFilter *filter = step->filters[index];
        if (!view->m_inlineProviders || !std::count(view->m_inlineProviders->filters().begin(),
                                                    view->m_inlineProviders->filters().end(), filter)) {
            if (auto self = weak.lock())
                (*self)(index + 1, current); // removed meanwhile
            return;
        }
        auto keep = weak.lock();
        filter->review(step->context, InlineCandidate{current, step->source}, [step, keep, index](const QString &answer) {
            if (answer.isEmpty() || !keep)
                return; // dropped
            (*keep)(index + 1, answer);
        });
    };
    (*next)(0, decodeToString(text, m_document->textEncoding()));
}

void EditorView::setInlineSuggestion(const QByteArray &text, qsizetype replaceAfter, qsizetype caret, const QString &display)
{
    invalidateLayouts();
    const bool multiLine = text.contains('\n') || text.contains('\r');
    if (display.contains(QLatin1Char('\n')))
        return; // previews are single-line
    QString shown = display;
    if (multiLine && shown.isEmpty()) { // the first line, and how many follow
        const QStringList lines = decodeToString(text, m_document->textEncoding()).split(QLatin1Char('\n'));
        shown = lines.front();
        shown.remove(QLatin1Char('\r'));
        shown += QStringLiteral("  ") + tr("⏎ +%n line(s)", nullptr, int(lines.size() - 1));
    }
    m_ghost = text;
    m_ghostOffered = false;
    m_ghostText = shown.isEmpty() ? decodeToString(text, m_document->textEncoding()) : shown;
    m_ghostReplaceAfter = replaceAfter;
    m_ghostCaret = caret >= 0 && caret <= text.size() ? caret : -1;
    m_ghostOffset = m_caret;
    viewport()->update();
}

void EditorView::clearInlineSuggestion()
{
    if (!m_ghostText.isEmpty())
        invalidateLayouts();
    m_ghostWanted = false;
    m_ghostOffered = false;
    ++m_ghostRequest; // pending answers are outdated now
    if (m_ghost.isEmpty())
        return;
    m_ghost.clear();
    m_ghostText.clear();
    m_ghostReplaceAfter = 0;
    m_ghostCaret = -1;
    viewport()->update();
}

bool EditorView::acceptInlineSuggestion()
{
    if (m_ghost.isEmpty() || m_caret != m_ghostOffset || m_document->isReadOnly())
        return false;
    const QByteArray text = m_ghost;
    const qint64 caret = m_ghostCaret >= 0 ? m_ghostCaret : text.size();
    const qint64 to = std::min<qint64>(m_document->size(), m_caret + m_ghostReplaceAfter);
    const qint64 from = m_caret;
    clearInlineSuggestion();
    m_document->breakUndoGroup();
    m_document->replace(from, to - from, text);
    m_document->breakUndoGroup();
    setCaretAfterEdit(from + caret);
    requestInlineSuggestion(); // suggestions can follow each other (the next attribute, key, ...)
    return true;
}

bool EditorView::acceptInlineSuggestionWord()
{
    if (m_ghost.isEmpty() || m_caret != m_ghostOffset || m_document->isReadOnly())
        return false;
    // A suggestion that places the caret or replaces text goes in whole.
    if (m_ghostCaret >= 0 || m_ghostReplaceAfter > 0)
        return acceptInlineSuggestion();
    const QString text = decodeToString(m_ghost, m_document->textEncoding());
    // The next word: leading blanks, then letters and digits, or one other character.
    qsizetype end = 0;
    while (end < text.size() && (text[end] == QLatin1Char(' ') || text[end] == QLatin1Char('\t')))
        ++end;
    if (end < text.size() && text[end].isLetterOrNumber()) {
        while (end < text.size() && (text[end].isLetterOrNumber() || text[end] == QLatin1Char('_')))
            ++end;
    } else if (end < text.size()) {
        ++end;
    }
    if (end >= text.size())
        return acceptInlineSuggestion();
    const QByteArray word = m_document->encodeText(text.left(end));
    const QByteArray rest = m_document->encodeText(text.mid(end));
    const qint64 from = m_caret;
    clearInlineSuggestion();
    m_document->breakUndoGroup();
    m_document->replace(from, 0, word);
    m_document->breakUndoGroup();
    setCaretAfterEdit(from + word.size());
    setInlineSuggestion(rest, 0); // the rest stays offered
    return true;
}

void EditorView::hideCompletions()
{
    m_completionWanted = false;
    if (m_completion)
        m_completion->hide();
}

bool EditorView::autoSignActive() const
{
    return m_settings.autoSign && m_structure->format() && !m_document->isReadOnly();
}

Indentation EditorView::indentation(IndentationSource *source) const
{
    const auto complete = [this](Indentation indentation) {
        if (indentation.size <= 0)
            indentation.size = tabWidth();
        return indentation;
    };
    if (m_fixedIndentation) {
        if (source)
            *source = IndentationSource::Fixed;
        return complete(*m_fixedIndentation);
    }
    // Detected once from the start of the text; while nothing is indented yet, again when the
    // document has grown by a few lines' worth.
    constexpr qint64 kSample = 256 * 1024;
    const qint64 size = m_document->size();
    if (!m_indentationDetected || (!m_detectedIndentation && size >= m_detectedAtSize + 256)) {
        m_detectedIndentation = detectIndentation(m_document->read(0, std::min(size, kSample)));
        m_indentationDetected = true;
        m_detectedAtSize = size;
    }
    if (m_detectedIndentation) {
        if (source)
            *source = IndentationSource::Detected;
        return complete(*m_detectedIndentation);
    }
    if (source)
        *source = IndentationSource::Default;
    // Nothing indented yet: spaces of the tab width when the Tab key inserts spaces, else the
    // format's unit or spaces.
    if (m_settings.tabInserts != TabInserts::Spaces) {
        if (const FormatPlugin *format = m_structure->format(); format && !format->defaultIndentUnit().isEmpty()) {
            const QByteArray unit = format->defaultIndentUnit();
            return complete(unit.startsWith('\t') ? Indentation{true, 0} : Indentation{false, int(unit.size())});
        }
    }
    return complete(Indentation{false, 0});
}

void EditorView::setFixedIndentation(std::optional<Indentation> indentation)
{
    if (indentation == m_fixedIndentation)
        return;
    m_fixedIndentation = indentation;
    if (!indentation)
        m_indentationDetected = false; // detect again
    emit indentationChanged();
}

void EditorView::setTabWidth(int width)
{
    width = std::max(0, width);
    if (width == m_tabWidth)
        return;
    m_tabWidth = width;
    invalidateLayouts();
    viewport()->update();
    emit viewportChanged(); // the minimap draws tabs too
    emit indentationChanged();
}

QByteArray EditorView::indentUnit() const
{
    const Indentation unit = indentation();
    return unit.tabs ? QByteArray(1, '\t') : QByteArray(unit.size, ' ');
}

QByteArray EditorView::tabText() const
{
    // A fixed indentation (.editorconfig, the user) decides, whatever the setting says.
    const TabInserts inserts = !m_fixedIndentation   ? m_settings.tabInserts
                               : m_fixedIndentation->tabs ? TabInserts::Tab
                                                          : TabInserts::Spaces;
    switch (inserts) {
    case TabInserts::Tab:
        return QByteArray(1, '\t');
    case TabInserts::Spaces: {
        // Up to the next tab stop (with a fixed indentation: the next level), counted from
        // where the text goes: the start of a selection it replaces.
        const qint64 at = selectionStart();
        const LineLayout layout = layoutAt(at);
        const int width = m_fixedIndentation ? indentation().size : tabWidth();
        int column = 0;
        for (const char c : m_document->read(layout.start, at - layout.start))
            column = c == '\t' ? (column / width + 1) * width : column + ((quint8(c) & 0xC0) == 0x80 ? 0 : 1);
        return QByteArray(width - column % width, ' ');
    }
    case TabInserts::Document:
        break;
    }
    return indentUnit();
}

TypingContext EditorView::typingContext(QByteArray &before, QByteArray &after, QByteArray &lineEnding,
                                        QByteArray &indentUnit) const
{
    const LineLayout layout = layoutAt(m_caret);
    before = m_document->read(layout.start, m_caret - layout.start);
    after = m_document->read(m_caret, 4096);
    lineEnding = m_document->lineEndingBytes();
    indentUnit = this->indentUnit();
    return TypingContext{before, after, lineEnding, indentUnit};
}

bool EditorView::applyTyping(const std::optional<TypingAction> &action)
{
    if (!action)
        return false;
    const qint64 from = std::max<qint64>(0, m_caret - action->removeBefore);
    const qint64 length = std::min<qint64>(m_caret + action->overwrite, m_document->size()) - from;
    const QByteArray &text = action->text;
    if (length == 0 && text.isEmpty())
        return true;
    if (length == text.size() && m_document->read(from, length) == text) { // only stepping over
        setCaretAfterEdit(from + (action->caret >= 0 ? action->caret : text.size()));
        return true;
    }
    m_document->replace(from, length, text);
    setCaretAfterEdit(from + (action->caret >= 0 ? action->caret : text.size()));
    return true;
}

void EditorView::insertNewline(bool softBreak)
{
    if (autoSignActive() && !hasSelection()) {
        QByteArray before, after, lineEnding, unit;
        TypingContext context = typingContext(before, after, lineEnding, unit);
        context.softBreak = softBreak;
        m_document->breakUndoGroup();
        const bool done = applyTyping(adjustTyping(formatAt(m_caret)->newline(context), TypingKey::Newline, U'\n', m_settings));
        m_document->breakUndoGroup();
        if (done) {
            requestInlineSuggestion();
            return;
        }
    }
    // Keep the indentation of the current line.
    const LineLayout layout = layoutAt(selectionStart());
    QByteArray indentation;
    for (const DisplayUnit &unit : layout.units) {
        if (layout.start + unit.byteOffset >= selectionStart() || charClass(unit) != Space || unit.byteLength != 1)
            break;
        indentation.append(char(unit.byte));
    }
    replaceSelection(m_document->lineEndingBytes() + indentation);
}

void EditorView::undo()
{
    const qint64 position = m_document->undo();
    if (position >= 0)
        setCaretAfterEdit(position);
}

void EditorView::redo()
{
    const qint64 position = m_document->redo();
    if (position >= 0)
        setCaretAfterEdit(position);
}

void EditorView::copy()
{
    if (!m_extraCursors.empty()) { // every cursor's selection, one per line
        QStringList parts;
        for (const Cursor &cursor : cursors()) {
            const qint64 start = std::min(cursor.anchor, cursor.caret);
            const qint64 length = std::max(cursor.anchor, cursor.caret) - start;
            if (length > 0 && length <= kMaxClipboardBytes)
                parts << decodeToString(m_document->read(start, length), m_document->textEncoding());
        }
        if (!parts.isEmpty())
            QGuiApplication::clipboard()->setText(parts.join(QLatin1Char('\n')));
        return;
    }
    const qint64 length = selectionEnd() - selectionStart();
    if (length <= 0 || length > kMaxClipboardBytes)
        return;
    QGuiApplication::clipboard()->setText(
        decodeToString(m_document->read(selectionStart(), length), m_document->textEncoding()));
}

void EditorView::cut()
{
    if (!m_extraCursors.empty()) {
        if (m_document->isReadOnly())
            return;
        copy();
        editAtCursors([](const MultiCursor &c, int) { return CursorEdit{c.start(), c.end(), {}}; });
        return;
    }
    if (!hasSelection() || m_document->isReadOnly())
        return;
    copy();
    replaceSelection({});
    m_document->breakUndoGroup();
}

void EditorView::paste()
{
    pasteText(QGuiApplication::clipboard()->text());
}

void EditorView::pasteText(QString text)
{
    if (text.isEmpty() || m_document->isReadOnly())
        return;
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n")).replace(QLatin1Char('\r'), QLatin1Char('\n'));
    if (!m_extraCursors.empty()) {
        // As many lines as cursors: one line each (columns move), otherwise all of it at each.
        QStringList lines = text.split(QLatin1Char('\n'));
        if (lines.size() > 1 && lines.back().isEmpty())
            lines.removeLast();
        const bool spread = lines.size() == cursorCount();
        const bool crlf = m_document->lineEnding() == Document::LineEnding::CRLF;
        editAtCursors([&](const MultiCursor &c, int index) {
            QByteArray part = m_document->encodeText(spread ? lines[index] : text);
            if (crlf)
                part.replace("\n", "\r\n");
            return CursorEdit{c.start(), c.end(), part};
        });
        return;
    }
    QByteArray bytes = m_document->encodeText(text);
    if (m_document->lineEnding() == Document::LineEnding::CRLF)
        bytes.replace("\n", "\r\n");
    m_document->breakUndoGroup();
    replaceSelection(bytes);
    m_document->breakUndoGroup();
}

void EditorView::selectAll()
{
    m_extraCursors.clear();
    m_anchor = 0;
    moveCaret(m_document->size(), true);
}

// ---------------------------------------------------------------- edit commands

const CommentSyntax *EditorView::commentSyntax() const
{
    FormatPlugin *format = formatAt(selectionStart() + 1); // an embedded language's comments there
    return format ? static_cast<const CommentSyntax *>(format->extension(kCommentSyntaxExtension)) : nullptr;
}

bool EditorView::comment(CommentAction action)
{
    const CommentSyntax *syntax = commentSyntax();
    if (!syntax)
        return false;
    const CommentSyntax markers = *syntax;
    return editLines([&markers, action](const FormatRequest &request) { return commentLines(request, markers, action); });
}

bool EditorView::convertCase(TextCase to)
{
    if (!hasSelection() || m_document->isReadOnly() || selectionEnd() - selectionStart() > kMaxLayoutBytes)
        return false;
    const QByteArray bytes = m_document->read(selectionStart(), selectionEnd() - selectionStart());
    const QString text = decodeToString(bytes, m_document->textEncoding());
    // Bytes that are invalid in the encoding (shown as xE4) or not representable are never
    // changed: such a selection is left as it is.
    if (m_document->encodeText(text) != bytes)
        return false;
    QString result;
    switch (to) {
    case TextCase::Upper:
        result = text.toUpper();
        break;
    case TextCase::Lower:
        result = text.toLower();
        break;
    case TextCase::Title: { // the first letter of every word up, the rest down
        result = text.toLower();
        QTextBoundaryFinder words(QTextBoundaryFinder::Word, result);
        for (qsizetype at = 0; at >= 0 && at < result.size(); at = words.toNextBoundary()) {
            words.setPosition(at);
            if ((words.boundaryReasons() & QTextBoundaryFinder::StartOfItem) && result.at(at).isLetter()) {
                const bool pair = result.at(at).isHighSurrogate() && at + 1 < result.size();
                const QString upper = result.mid(at, pair ? 2 : 1).toUpper();
                if (upper.size() == (pair ? 2 : 1))
                    result.replace(at, upper.size(), upper);
            }
        }
        break;
    }
    case TextCase::Invert:
        result.reserve(text.size());
        for (const QChar c : text)
            result += c.isUpper() ? c.toLower() : c.isLower() ? c.toUpper() : c;
        break;
    }
    const QByteArray converted = m_document->encodeText(result);
    if (converted == bytes)
        return true;
    return replaceSelectionAndSelect(converted);
}

bool EditorView::deleteSelection()
{
    if (!hasSelection() || m_document->isReadOnly())
        return false;
    return replaceSelectionAndSelect({});
}

void EditorView::beginEndSelect(bool column)
{
    if (m_selectMark < 0) {
        m_selectMark = m_caret;
        m_selectMarkColumn = column;
        return;
    }
    const qint64 start = std::min<qint64>(m_selectMark, m_document->size());
    const bool asColumn = m_selectMarkColumn;
    m_selectMark = -1;
    m_selectMarkColumn = false;
    if (asColumn)
        selectColumn(start, m_caret);
    else
        setSelection(start, m_caret);
}

void EditorView::addBasicContextActions(QMenu *menu)
{
    const bool editable = !m_document->isReadOnly();
    menu->addAction(tr("Cu&t"), this, &EditorView::cut)->setEnabled(editable && hasSelection());
    menu->addAction(tr("&Copy"), this, &EditorView::copy)->setEnabled(hasSelection());
    menu->addAction(tr("&Paste"), this, &EditorView::paste)->setEnabled(editable);
    menu->addAction(tr("&Delete"), this, &EditorView::deleteSelection)->setEnabled(editable && hasSelection());
    menu->addSeparator();
    menu->addAction(tr("Select &All"), this, &EditorView::selectAll);
}

void EditorView::fillContextMenu(QMenu *menu, qint64 offset)
{
    if (m_contextMenuBuilder)
        m_contextMenuBuilder(menu, offset);
    else
        addBasicContextActions(menu);
}

void EditorView::contextMenuEvent(QContextMenuEvent *event)
{
    if (event->reason() == QContextMenuEvent::Mouse && event->pos().x() < m_gutterWidth)
        return; // the gutter (bookmarks, folding) has no menu
    qint64 offset = m_caret;
    if (event->reason() == QContextMenuEvent::Mouse) {
        offset = offsetAtPoint(event->pos());
        // A click outside the selection moves the caret there, like in other editors.
        if (!(hasSelection() && offset >= selectionStart() && offset <= selectionEnd()))
            setSelection(offset, offset);
    }
    QMenu menu(this);
    fillContextMenu(&menu, offset);
    if (menu.isEmpty())
        return;
    const QPoint at = event->reason() == QContextMenuEvent::Mouse
                          ? event->globalPos()
                          : viewport()->mapToGlobal(inputMethodQuery(Qt::ImCursorRectangle).toRect().bottomLeft());
    menu.exec(at);
}

// ---------------------------------------------------------------- folding

void EditorView::changeFolds(const std::function<bool()> &change)
{
    const qint64 top = firstVisibleLine(); // with the folds as they were
    const int topRow = m_topRow;
    if (!change())
        return;
    updateScrollBars();
    setTopPosition(m_folds.isHidden(top) ? m_folds.lineAtVisibleIndex(m_folds.visibleIndex(top)) : top,
                   m_folds.isHidden(top) ? 0 : topRow);
    emit foldingChanged();
    viewport()->update();
}

void EditorView::validateFolds()
{
    if (m_structure->isPending())
        return; // the regions do not match the text yet
    if (!m_inlineFolds.empty()) {
        bool changed = false;
        for (auto it = m_inlineFolds.begin(); it != m_inlineFolds.end();) {
            const int node = m_structure->containerStartingAt(it->first);
            const StructureNode *container = node >= 0 ? &m_structure->tree()->nodes[size_t(node)] : nullptr;
            if (!container || !container->closed) {
                it = m_inlineFolds.erase(it);
                changed = true;
                continue;
            }
            if (container->end - 1 != it->second) {
                it->second = container->end - 1;
                changed = true;
            }
            ++it;
        }
        if (changed)
            inlineFoldsChanged();
    }
    changeFolds([this] {
        bool changed = false;
        for (const FoldingModel::Fold &fold : std::vector<FoldingModel::Fold>(m_folds.folds())) {
            const FoldRegion *region = m_structure->foldRegionAt(fold.start);
            if (!region)
                changed = m_folds.unfold(fold.start) || changed;
            else if (region->endLine != fold.end)
                changed = m_folds.fold(fold.start, region->endLine) || changed;
        }
        return changed;
    });
}

bool EditorView::toggleFold(qint64 line)
{
    return isFolded(line) ? unfoldAt(line) : (m_structure->foldRegionAt(line) && foldAt(line));
}

bool EditorView::foldAt(qint64 line)
{
    // Inside a formatted line: the innermost block around the caret that lies in this line.
    if (formatting() && line == caretLine() && m_structure->tree() && !m_structure->isPending()) {
        const LineLayout layout = layoutAt(m_caret);
        const qint64 lineEnd = layout.start + layout.bytes.size();
        for (int node = m_structure->containerAt(m_caret); node >= 0;
             node = m_structure->tree()->nodes[size_t(node)].parent) {
            const StructureNode &container = m_structure->tree()->nodes[size_t(node)];
            if (container.start < layout.start || container.end - 1 >= lineEnd || !container.closed)
                break; // reaches beyond the line: a line fold
            if (container.childCount > 0 && !isInlineFolded(container.start)
                && inlineFoldableAt(layout, layout.rowOfUnit(unitIndexAt(layout, container.start))) == container.start)
                return foldInline(container.start, container.end - 1);
        }
    }
    const FoldRegion *region = m_structure->foldRegionAt(line);
    if (!region || isFolded(line))
        region = m_structure->foldRegionContaining(line);
    while (region && isFolded(region->startLine)) // already folded: the one around it
        region = m_structure->foldRegionContaining(region->startLine - 1);
    if (!region)
        return false;
    const FoldRegion target = *region;
    changeFolds([this, target] { return m_folds.fold(target.startLine, target.endLine); });
    if (m_folds.isHidden(caretLine())) // the caret goes to the header line
        moveCaret(layoutLine(target.startLine).decodedEnd, false);
    return true;
}

bool EditorView::unfoldAt(qint64 line)
{
    bool done = false;
    changeFolds([this, line, &done] { return done = m_folds.unfold(line); });
    if (!done && line == caretLine()) { // a folded block right after the caret, inside the line
        const qint64 caret = m_caret;
        done = unfoldInline([caret](qint64 open, qint64 close) { return caret >= open && caret <= close; });
    }
    return done;
}

void EditorView::foldAll()
{
    // Blocks inside formatted lines (both brackets in one line).
    if (formatting() && m_structure->tree() && !m_structure->isPending()) {
        const auto &nodes = m_structure->tree()->nodes;
        std::vector<std::pair<qint64, qint64>> folds;
        for (const StructureNode &node : nodes) {
            if ((node.kind == StructureNode::Kind::Object || node.kind == StructureNode::Kind::Array) && node.closed
                && node.childCount > 0 && m_document->lineOfOffset(node.start) == m_document->lineOfOffset(node.end - 1)
                && layoutAt(node.start).rowCount() > 1)
                folds.emplace_back(node.start, node.end - 1);
        }
        if (!folds.empty()) {
            std::vector<std::pair<qint64, qint64>> merged;
            std::merge(m_inlineFolds.begin(), m_inlineFolds.end(), folds.begin(), folds.end(), std::back_inserter(merged));
            merged.erase(std::unique(merged.begin(), merged.end(),
                                     [](const auto &a, const auto &b) { return a.first == b.first; }),
                         merged.end());
            m_inlineFolds = std::move(merged);
            inlineFoldsChanged();
            for (const auto &[open, close] : m_inlineFolds) { // the caret goes before the outermost placeholder
                if (m_caret > open + 1 && m_caret <= close) {
                    moveCaret(open + 1, false);
                    break;
                }
            }
        }
    }
    const std::vector<FoldRegion> regions = m_structure->foldRegions();
    changeFolds([this, &regions] {
        bool changed = false;
        for (const FoldRegion &region : regions)
            changed = m_folds.fold(region.startLine, region.endLine) || changed;
        return changed;
    });
    if (m_folds.isHidden(caretLine())) {
        qint64 header = caretLine();
        while (m_folds.isHidden(header))
            header = m_folds.previousVisible(header + 1) == header ? header - 1 : m_folds.previousVisible(header + 1);
        moveCaret(layoutLine(header).decodedEnd, false);
    }
}

void EditorView::unfoldAll()
{
    changeFolds([this] {
        const bool had = !m_folds.isEmpty();
        m_folds.clear();
        return had;
    });
    unfoldInline([](qint64, qint64) { return true; });
}

bool EditorView::isInlineFolded(qint64 openOffset) const
{
    return std::binary_search(m_inlineFolds.begin(), m_inlineFolds.end(), std::pair<qint64, qint64>(openOffset, 0),
                              [](const auto &a, const auto &b) { return a.first < b.first; });
}

bool EditorView::toggleInlineFold(qint64 openOffset)
{
    if (isInlineFolded(openOffset))
        return unfoldInline([openOffset](qint64 open, qint64) { return open == openOffset; });
    const int node = m_structure->containerStartingAt(openOffset);
    if (node < 0)
        return false;
    const StructureNode &container = m_structure->tree()->nodes[size_t(node)];
    return container.closed && foldInline(container.start, container.end - 1);
}

bool EditorView::foldInline(qint64 open, qint64 close)
{
    const auto it = std::lower_bound(m_inlineFolds.begin(), m_inlineFolds.end(), std::pair<qint64, qint64>(open, close));
    if (it != m_inlineFolds.end() && it->first == open)
        return false;
    m_inlineFolds.insert(it, {open, close});
    inlineFoldsChanged();
    if (m_caret > open + 1 && m_caret <= close) // the caret goes before the placeholder
        moveCaret(open + 1, false);
    return true;
}

bool EditorView::unfoldInline(const std::function<bool(qint64 open, qint64 close)> &which)
{
    const auto before = m_inlineFolds.size();
    std::erase_if(m_inlineFolds, [&which](const auto &fold) { return which(fold.first, fold.second); });
    if (m_inlineFolds.size() == before)
        return false;
    inlineFoldsChanged();
    return true;
}

void EditorView::inlineFoldsChanged()
{
    invalidateLayouts();
    updateScrollBars();
    emit foldingChanged();
    viewport()->update();
}

qint64 EditorView::inlineFoldableAt(const LineLayout &layout, int row) const
{
    if (!formatting() || !m_structure->tree() || m_structure->isPending() || row + 1 > layout.rowCount())
        return -1;
    // The last unit of the row that is shown: an opening bracket?
    int i = layout.rowEnd(row) - 1;
    while (i >= layout.rowBegin(row)
           && ((!layout.collapsed.empty() && layout.collapsed[size_t(i)] != 0)
               || charClass(layout.units[size_t(i)]) == Space))
        --i;
    if (i < layout.rowBegin(row))
        return -1;
    const qint64 offset = layout.start + layout.units[size_t(i)].byteOffset;
    const char bracket = layout.bytes.at(layout.units[size_t(i)].byteOffset);
    if (bracket != '{' && bracket != '[')
        return -1;
    const int node = m_structure->containerStartingAt(offset);
    if (node < 0)
        return -1;
    const StructureNode &container = m_structure->tree()->nodes[size_t(node)];
    // Both brackets in this line, and something between them.
    if (!container.closed || container.end - 1 >= layout.start + layout.bytes.size() || container.childCount == 0)
        return -1;
    if (row + 1 == layout.rowCount() && !isInlineFolded(offset))
        return -1; // the block is not split into rows
    return offset;
}

QString EditorView::foldPlaceholder(qint64 line) const
{
    for (const FoldingModel::Fold &fold : m_folds.folds()) {
        if (fold.start == line) {
            QString closing = displayedLineText(fold.end).trimmed();
            if (closing.size() > 30)
                closing = closing.left(30) + QStringLiteral("…");
            return closing.isEmpty() ? QStringLiteral("⋯") : QStringLiteral("⋯ ") + closing;
        }
    }
    return {};
}

qreal EditorView::placeholderX(const LineLayout &layout) const
{
    return layout.rowWidth(layout.rowCount() - 1) + m_spaceWidth;
}

void EditorView::onContentsChanged()
{
    m_caret = std::min(m_caret, m_document->size());
    m_anchor = std::min(m_anchor, m_document->size());
    m_minimap->invalidate();
    viewport()->update();
}

// ---------------------------------------------------------------- input

bool EditorView::event(QEvent *event)
{
    // Tab inserts a tab character instead of moving the focus.
    if (event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        if (key->key() == Qt::Key_Tab || key->key() == Qt::Key_Backtab) {
            keyPressEvent(key);
            return true;
        }
    }
    return QAbstractScrollArea::event(event);
}

void EditorView::keyPressEvent(QKeyEvent *event)
{
    if (m_reading && readingKey(event))
        return;
    const bool shift = event->modifiers() & Qt::ShiftModifier;
    const bool control = event->modifiers() & Qt::ControlModifier;
    const bool readOnly = m_document->isReadOnly();

    if (event->key() == Qt::Key_Insert && !(event->modifiers() & ~Qt::KeypadModifier)) {
        setOverwriteMode(!m_overwrite); // Shift/Ctrl+Insert are paste and copy
        return;
    }
    // Several cursors, column selection, Ctrl+D.
    if (!isCompletionVisible() && handleMultiCursorKey(event))
        return;
    if (control && event->key() == Qt::Key_Space) {
        showCompletions();
        return;
    }
    if (!m_ghost.isEmpty() && !isCompletionVisible()) {
        if (event->key() == Qt::Key_Tab && acceptInlineSuggestion())
            return;
        if (event->key() == Qt::Key_Right && control && !shift && acceptInlineSuggestionWord())
            return;
        if (event->key() == Qt::Key_Escape) {
            clearInlineSuggestion();
            return;
        }
    }
    if (isCompletionVisible()) {
        switch (event->key()) {
        case Qt::Key_Up:
            m_completion->moveSelection(-1);
            return;
        case Qt::Key_Down:
            m_completion->moveSelection(1);
            return;
        case Qt::Key_PageUp:
            m_completion->moveSelection(-8);
            return;
        case Qt::Key_PageDown:
            m_completion->moveSelection(8);
            return;
        case Qt::Key_Return:
        case Qt::Key_Enter:
        case Qt::Key_Tab:
            acceptCompletion(m_completion->currentIndex());
            return;
        case Qt::Key_Escape:
            hideCompletions();
            return;
        case Qt::Key_Backspace:
            break; // handled below; the list follows
        default:
            if (event->text().isEmpty() || !event->text().at(0).isPrint())
                hideCompletions(); // e.g. Left, Home: the list closes
            break;
        }
    }

    if (event->key() == Qt::Key_Escape && m_pointer) { // the command line's pointer
        setPointer(std::nullopt);
        return;
    }
    switch (event->key()) {
    case Qt::Key_Left:
        if (hasSelection() && !shift && !control)
            moveCaret(selectionStart(), false);
        else
            moveCaret(control ? wordBoundary(m_caret, -1) : previousBoundary(m_caret), shift);
        return;
    case Qt::Key_Right:
        if (hasSelection() && !shift && !control)
            moveCaret(selectionEnd(), false);
        else
            moveCaret(control ? wordBoundary(m_caret, 1) : nextBoundary(m_caret), shift);
        return;
    case Qt::Key_Up:
        if (control)
            scrollRows(-1);
        else
            moveVertically(-1, shift);
        return;
    case Qt::Key_Down:
        if (control)
            scrollRows(1);
        else
            moveVertically(1, shift);
        return;
    case Qt::Key_PageUp:
        movePage(-1, shift);
        return;
    case Qt::Key_PageDown:
        movePage(1, shift);
        return;
    case Qt::Key_Home:
        if (control) {
            moveCaret(0, shift);
        } else {
            // Smart home: first non-blank character, then column 1.
            const LineLayout layout = layoutAt(m_caret);
            int i = 0;
            while (i < int(layout.units.size()) && charClass(layout.units[size_t(i)]) == Space)
                ++i;
            const qint64 indented = boundaryOffset(layout, i);
            moveCaret(m_caret == indented || !m_settings.smartHome ? layout.start : indented, shift);
        }
        return;
    case Qt::Key_End:
        moveCaret(control ? m_document->size() : layoutAt(m_caret).decodedEnd, shift);
        return;
    case Qt::Key_Backspace:
        if (readOnly)
            return;
        if (hasSelection()) {
            replaceSelection({});
        } else if (!control && autoSignActive() && [this] {
                       QByteArray before, after, lineEnding, unit;
                       const TypingContext context = typingContext(before, after, lineEnding, unit);
                       return applyTyping(adjustTyping(formatAt(m_caret)->backspace(context), TypingKey::Backspace, 0, m_settings));
                   }()) {
            // Auto-Sign removed an empty pair such as "{}"
        } else if (const qint64 from = control ? wordBoundary(m_caret, -1) : previousBoundary(m_caret);
                   from < m_caret) {
            m_document->remove(from, m_caret - from);
            setCaretAfterEdit(from);
        }
        if (isCompletionVisible())
            requestCompletions(0);
        return;
    case Qt::Key_Delete:
        if (readOnly)
            return;
        if (hasSelection()) {
            replaceSelection({});
        } else if (const qint64 to = control ? wordBoundary(m_caret, 1) : nextBoundary(m_caret); to > m_caret) {
            m_document->remove(m_caret, to - m_caret);
            setCaretAfterEdit(m_caret);
        }
        return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (!readOnly)
            insertNewline(control); // Ctrl+Enter: a new line inside the same list item
        return;
    case Qt::Key_Tab:
        // A selection over a line break indents its lines, as in other editors.
        if (!readOnly && !(hasSelection() && lineStartAt(selectionStart()) != lineStartAt(selectionEnd()) && indentLines(false)))
            insertText(QString::fromLatin1(tabText()));
        return;
    case Qt::Key_Backtab:
        if (!readOnly)
            indentLines(true);
        return;
    default:
        break;
    }

    // AltGr arrives as Ctrl+Alt on Windows (e.g. '@' on a German keyboard).
    const bool altGr = control && (event->modifiers() & Qt::AltModifier);
    const QString text = event->text();
    if (!readOnly && !text.isEmpty() && (!control || altGr) && text.at(0).isPrint()) {
        insertText(text);
        return;
    }
    QAbstractScrollArea::keyPressEvent(event);
}

void EditorView::inputMethodEvent(QInputMethodEvent *event)
{
    if (!event->commitString().isEmpty() && !m_document->isReadOnly())
        insertText(event->commitString());
    event->accept();
}

QVariant EditorView::inputMethodQuery(Qt::InputMethodQuery query) const
{
    switch (query) {
    case Qt::ImEnabled:
        return true;
    case Qt::ImCursorRectangle: {
        // Walk the visible rows to find where the caret is drawn.
        const LineLayout layout = layoutAt(m_caret);
        LineLayout current = layoutAt(m_topStart);
        int y = -m_topPixel;
        for (int row = 0; row < std::min(m_topRow, current.rowCount()); ++row)
            y -= rowHeight(current, row);
        while (current.start < layout.start && y < viewport()->height()) {
            for (int row = 0; row < current.rowCount(); ++row)
                y += rowHeight(current, row);
            const qint64 next = nextLineStart(current);
            if (next < 0)
                break;
            current = layoutAt(next);
        }
        const auto [row, x] = rowAndX(layout, m_caret);
        for (int r = 0; r < row; ++r)
            y += rowHeight(layout, r);
        return QRect(int(textOriginX() + x), int(y + rowBaseline(layout, row) - m_ascent), 1, m_lineHeight);
    }
    default:
        return QAbstractScrollArea::inputMethodQuery(query);
    }
}

void EditorView::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return QAbstractScrollArea::mousePressEvent(event);
    m_inlayMousePressed = true;
    hideCompletions();
    const QPoint point = event->position().toPoint();
    // Alt+click adds a cursor, Alt+drag makes a column selection.
    if ((event->modifiers() & Qt::AltModifier) && !(event->modifiers() & Qt::ControlModifier) && point.x() >= m_gutterWidth) {
        m_columnDrag = true;
        m_columnDragged = false;
        m_columnFrom = point;
        m_cursorsBeforeDrag = allCursors();
        return;
    }
    m_extraCursors.clear();
    // Ctrl+Click follows a link; in the reading view a plain click does.
    if ((m_reading || (event->modifiers() & Qt::ControlModifier)) && point.x() >= m_gutterWidth) {
        if (const auto link = linkAtOffset(offsetAtPoint(point))) {
            if (const QUrl url(link->target); (event->modifiers() & Qt::ShiftModifier) && isWebLink(url))
                emit linkSourceRequested(url); // the source in w+ instead of the browser
            else
                openLink(link->target);
            return;
        }
        if (!m_reading && goToDefinition(offsetAtPoint(point)))
            return;
    }
    // Rendered view: a click on a checkbox toggles it, a click on an image selects it, and
    // the handle at the corner of a selected image resizes it.
    QRectF objectRect;
    if (const auto hit = objectAtPoint(point, &objectRect); hit && !(event->modifiers() & Qt::ShiftModifier)) {
        const auto &[objectLayout, object] = *hit;
        const qint64 start = objectLayout.start + objectLayout.units[size_t(object.first)].byteOffset;
        const qint64 end = object.last < int(objectLayout.units.size())
                               ? objectLayout.start + objectLayout.units[size_t(object.last)].byteOffset
                               : objectLayout.decodedEnd;
        if (object.object.kind == InlineObject::Kind::Checkbox) {
            const Document::ReadingEdit allowed(m_document); // the reading view lets checkboxes change
            if (!m_document->isReadOnly() && !object.object.toggled.isEmpty())
                replaceElsewhere(start, end - start, object.object.toggled);
            return;
        }
        if (object.object.kind == InlineObject::Kind::Contents) { // a table of contents: go to the heading
            const int entry = contentsEntryAt(object, objectRect, point, m_lineHeight);
            if (entry >= 0) {
                const qint64 target = object.entries[size_t(entry)].offset;
                setSelection(target, target);
                setTop(target, 0);
                return;
            }
        }
        const QRectF handle(objectRect.right() - 6, objectRect.bottom() - 6, 12, 12);
        if (m_selectedImage == start && handle.contains(point) && !m_document->isReadOnly()) {
            m_resizeImage = start;
            m_resizeLength = end - start;
            m_resizeWidth = objectRect.width();
            m_resizeStartWidth = objectRect.width();
            m_resizePressX = point.x();
            m_resizeRatio = objectRect.width() > 0 ? objectRect.height() / objectRect.width() : 1;
        } else if (objectRect.contains(point)) {
            m_selectedImage = start;
            viewport()->update();
            return;
        }
        if (m_resizeImage >= 0)
            return;
    }
    if (m_selectedImage >= 0) {
        m_selectedImage = -1;
        viewport()->update();
    }
    const auto [layout, row] = rowAtPoint(point);
    const qint64 line = m_document->lineOfOffset(layout.start);
    if (point.x() < m_gutterWidth && annotationArea().contains(point)) {
        if (line >= 0)
            emit annotationClicked(line);
        return;
    }
    if (point.x() < m_gutterWidth) { // the fold margin folds, the rest of the gutter sets bookmarks
        const int colorColumn = kBookmarkWidth + m_numbersWidth;
        if (m_colorColumnWidth > 0 && row == 0 && point.x() >= colorColumn - 2 && point.x() < colorColumn + m_colorColumnWidth
            && !layout.colorLiterals.empty()) {
            editGutterColor(layout.start, layout.colorLiterals, event->globalPosition().toPoint());
            return;
        }
        if (bookmarkClickArea().contains(point)) {
            m_document->marks()->toggleBookmark(layout.start);
            return;
        }
        // The line numbers and the change bar select whole lines (like Notepad++): a click one
        // line, dragging more, Shift+click from the selection's start.
        const int linesRight = m_foldMarginX >= 0 ? m_foldMarginX : m_annotationX >= 0 ? m_annotationX : m_gutterWidth;
        if (point.x() < linesRight) {
            if (event->modifiers() & Qt::ShiftModifier) { // the anchor stays, as in the text
                m_lineDragStart = m_anchor;
                m_lineDragEnd = m_anchor;
            } else {
                m_lineDragStart = layout.start;
                m_lineDragEnd = nextLineStart(layout);
            }
            m_lineDrag = true;
            selectLinesTo(point);
            return;
        }
        if (m_foldMarginX >= 0 && point.x() >= m_foldMarginX && point.x() < m_foldMarginX + kFoldMarginWidth) {
            if (row == 0 && line >= 0 && (isFolded(line) || m_structure->foldRegionAt(line)))
                toggleFold(line);
            else if (const qint64 open = inlineFoldableAt(layout, row); open >= 0)
                toggleInlineFold(open);
        }
        return;
    }
    // A third click soon after a double click selects the line (dragging selects more lines).
    if (m_doubleClickAt >= 0 && QDateTime::currentMSecsSinceEpoch() - m_doubleClickAt <= QGuiApplication::styleHints()->mouseDoubleClickInterval()
        && (point - m_doubleClickPoint).manhattanLength() <= QGuiApplication::styleHints()->startDragDistance()
        && !(event->modifiers() & Qt::ShiftModifier)) {
        m_doubleClickAt = -1;
        const LineLayout clicked = layoutAt(offsetAtPoint(point));
        m_lineDragStart = clicked.start;
        m_lineDragEnd = clicked.hasEnding ? clicked.next : clicked.contentEnd;
        m_lineDrag = true;
        m_anchor = m_lineDragStart;
        moveCaret(m_lineDragEnd, true);
        return;
    }
    // Pressed inside the selection: a drag moves the text (with Ctrl copies it), a click places the caret.
    if (!(event->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier)) && hasSelection() && m_extraCursors.empty()) {
        const qint64 offset = offsetAtPoint(point);
        if (offset > selectionStart() && offset < selectionEnd()) {
            m_dragPending = true;
            m_dragFrom = point;
            return;
        }
    }
    const qreal x = point.x() - textOriginX();
    if (line >= 0 && isFolded(line) && row + 1 == layout.rowCount() && x >= placeholderX(layout)) {
        unfoldAt(line); // a click on the "⋯ }" placeholder of a folded line opens it
        return;
    }
    for (const auto &[unit, text] : layout.placeholders) { // the same inside a formatted line
        const qreal left = layout.x[size_t(unit)];
        if (layout.rowOfUnit(unit) == row && x >= left && x < left + layout.advance[size_t(unit)]) {
            toggleInlineFold(layout.start + layout.units[size_t(unit)].byteOffset - 1);
            return;
        }
    }
    moveCaret(offsetAtPoint(point), event->modifiers() & Qt::ShiftModifier);
}

void EditorView::mouseMoveEvent(QMouseEvent *event)
{
    // The mark of a tooltip goes when the mouse leaves its line.
    if (m_hoverLineStart >= 0 && layoutAt(offsetAtPoint(event->position().toPoint())).start != m_hoverLineStart)
        clearHoverMark();
    if (m_annotationX >= 0) { // the lines of the annotation under the mouse stand out
        QString key;
        if (annotationArea().contains(event->position().toPoint())) {
            const qint64 line = lineAtPoint(event->position().toPoint());
            if (line >= 0 && line < qint64(m_annotations.size()))
                key = m_annotations[size_t(line)].key;
        }
        if (key != m_annotationHover) {
            m_annotationHover = key;
            viewport()->update(QRect(m_annotationX, 0, m_annotationWidth, viewport()->height()));
        }
    }
    if (m_resizeImage >= 0 && (event->buttons() & Qt::LeftButton)) {
        m_resizeWidth = std::max<qreal>(16, m_resizeStartWidth + event->position().x() - m_resizePressX);
        viewport()->update();
        return;
    }
    if (m_columnDrag && (event->buttons() & Qt::LeftButton)) {
        const QPoint point = event->position().toPoint();
        if ((point - m_columnFrom).manhattanLength() < 3 && !m_columnDragged)
            return;
        m_columnDragged = true;
        const qreal originX = textOriginX();
        columnSelect(layoutAt(offsetAtPoint(m_columnFrom)).start, std::max<qreal>(0, m_columnFrom.x() - originX),
                     layoutAt(offsetAtPoint(point)).start, std::max<qreal>(0, point.x() - originX));
        return;
    }
    if (m_lineDrag && (event->buttons() & Qt::LeftButton)) {
        selectLinesTo(event->position().toPoint());
        return;
    }
    if (m_dragPending && (event->buttons() & Qt::LeftButton)) {
        if ((event->position().toPoint() - m_dragFrom).manhattanLength() < QGuiApplication::styleHints()->startDragDistance())
            return;
        m_dragPending = false;
        const qint64 start = selectionStart();
        const qint64 length = selectionEnd() - start;
        if (length > kMaxClipboardBytes)
            return;
        auto *data = new QMimeData;
        data->setText(decodeToString(m_document->read(start, length), m_document->textEncoding()));
        auto *drag = new QDrag(this);
        drag->setMimeData(data);
        m_dropDone = false;
        const Qt::DropAction action = drag->exec(m_document->isReadOnly() ? Qt::CopyAction : Qt::CopyAction | Qt::MoveAction,
                                                 Qt::MoveAction);
        // Dropped into another program or another document: a move takes the text away here.
        if (action == Qt::MoveAction && !m_dropDone && !m_document->isReadOnly()
            && selectionStart() == start && selectionEnd() - start == length)
            replaceSelection({});
        m_dropDone = false;
        return;
    }
    if (event->buttons() & Qt::LeftButton) {
        moveCaret(offsetAtPoint(event->position().toPoint()), true);
        return;
    }
    // A link under the mouse is highlighted; with Ctrl the cursor shows that a click opens it.
    std::optional<Link> link;
    if (m_structure->format() && event->position().x() >= m_gutterWidth) {
        const qint64 offset = offsetAtPoint(event->position().toPoint());
        link = linkAtOffset(offset);
        // With Ctrl, a word with a definition in this document looks like a link.
        if (!link && (event->modifiers() & Qt::ControlModifier))
            link = definitionAt(offset);
    }
    const bool changed = link.has_value() != m_hoverLink.has_value()
                         || (link && (link->start != m_hoverLink->start || link->end != m_hoverLink->end));
    m_hoverLink = link;
    Qt::CursorShape cursor = link && (m_reading || (event->modifiers() & Qt::ControlModifier)) ? Qt::PointingHandCursor
                             : m_reading                                                     ? Qt::ArrowCursor
                                                                                             : Qt::IBeamCursor;
    qint64 hoverEntry = -1;
    if (!link && rendering()) {
        QRectF rect;
        if (const auto hit = objectAtPoint(event->position().toPoint(), &rect)) {
            const auto &[objectLayout, object] = *hit;
            const qint64 start = objectLayout.start + objectLayout.units[size_t(object.first)].byteOffset;
            const QRectF handle(rect.right() - 6, rect.bottom() - 6, 12, 12);
            if (object.object.kind == InlineObject::Kind::Contents) {
                const int entry = contentsEntryAt(object, rect, event->position(), m_lineHeight);
                hoverEntry = entry >= 0 ? object.entries[size_t(entry)].offset : -1;
                if (entry >= 0)
                    cursor = Qt::PointingHandCursor;
            } else if (object.object.kind == InlineObject::Kind::Checkbox)
                cursor = Qt::PointingHandCursor;
            else if (start == m_selectedImage && handle.contains(event->position()))
                cursor = Qt::SizeFDiagCursor;
            else if (rect.contains(event->position()))
                cursor = Qt::ArrowCursor;
        }
    }
    viewport()->setCursor(cursor);
    if (changed || hoverEntry != m_hoverEntry) {
        m_hoverEntry = hoverEntry;
        viewport()->update();
    }
}

void EditorView::selectLinesTo(const QPoint &point)
{
    // Lines further down end at the next line's start (the line break selected too), lines
    // further up keep the pressed line selected from below.
    const LineLayout line = layoutAt(offsetAtPoint(QPoint(m_gutterWidth, point.y())));
    if (line.start >= m_lineDragStart) {
        m_anchor = m_lineDragStart;
        moveCaret(nextLineStart(line), true);
    } else {
        m_anchor = m_lineDragEnd;
        moveCaret(line.start, true);
    }
}

void EditorView::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && m_inlayMousePressed) {
        m_inlayMousePressed = false;
        m_inlayReleasedAt = QDateTime::currentMSecsSinceEpoch();
        updateInlayHints(); // after the double-click time
    }
    if (m_dragPending && event->button() == Qt::LeftButton) { // a click in the selection, no drag
        m_dragPending = false;
        moveCaret(offsetAtPoint(event->position().toPoint()), false);
        return;
    }
    if (m_lineDrag && event->button() == Qt::LeftButton) {
        m_lineDrag = false;
        return;
    }
    if (m_columnDrag && event->button() == Qt::LeftButton) {
        m_columnDrag = false;
        if (!m_columnDragged) { // Alt+click: one more cursor
            const qint64 offset = offsetAtPoint(m_columnFrom);
            std::vector<MultiCursor> all = m_cursorsBeforeDrag;
            for (MultiCursor &cursor : all)
                cursor.primary = false;
            all.push_back({offset, offset, -1, true});
            setCursors(std::move(all));
        }
        return;
    }
    if (m_resizeImage < 0 || event->button() != Qt::LeftButton)
        return QAbstractScrollArea::mouseReleaseEvent(event);
    // The format writes the new width into the image's markup (one undo step).
    const qint64 start = m_resizeImage;
    const qint64 length = m_resizeLength;
    const int width = qRound(m_resizeWidth * 100.0 / m_zoomPercent);
    m_resizeImage = -1;
    const bool moved = std::abs(m_resizeWidth - m_resizeStartWidth) >= 1;
    if (FormatPlugin *format = m_structure->format(); format && moved && !m_document->isReadOnly()) {
        if (const auto markup = format->resizedImage(m_document->read(start, length), width))
            replaceElsewhere(start, length, *markup);
    }
    viewport()->update();
}

void EditorView::keyReleaseEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Control) {
        viewport()->setCursor(Qt::IBeamCursor);
        // A definition only looks like a link while Ctrl is held.
        if (m_hoverLink && m_hoverLink->definition >= 0) {
            m_hoverLink.reset();
            viewport()->update();
        }
    }
    QAbstractScrollArea::keyReleaseEvent(event);
}

QFont EditorView::inlayFont() const
{
    QFont small = font();
    small.setPointSizeF(std::max(6.0, font().pointSizeF() * 0.85));
    return small;
}

bool EditorView::inlayHintsOnAllLines() const
{
    return m_settings.showInlayHints && m_settings.inlayHintsAllLines && !isLargeFile();
}

std::vector<InlayHint> EditorView::lineInlayHints(qint64 start, const QByteArray &bytes) const
{
    const QByteArray line = bytes.left(4096);
    FormatPlugin *format = line.isEmpty() ? nullptr : formatAt(start + 1); // the line's first character
    if (!format)
        return {};
    const std::shared_ptr<const StructureTree> tree = m_structure->tree();
    InlayRequest request;
    request.tree = tree.get();
    request.lineStart = start;
    request.line = line;
    // Formats name the arguments of the call around the caret: ask once at the end of the line
    // and once inside each bracket, so every call of the line gets its names.
    std::vector<InlayHint> hints;
    const auto ask = [&](qsizetype caret) {
        request.caret = caret;
        for (InlayHint &hint : format->inlayHints(request))
            if (std::none_of(hints.begin(), hints.end(), [&](const InlayHint &h) { return h.offset == hint.offset; }))
                hints.push_back(std::move(hint));
    };
    ask(line.size());
    for (qsizetype open = line.indexOf('('); open >= 0; open = line.indexOf('(', open + 1))
        ask(open + 1);
    std::sort(hints.begin(), hints.end(), [](const InlayHint &a, const InlayHint &b) { return a.offset < b.offset; });
    return hints;
}

void EditorView::updateInlayHints()
{
    // While the mouse clicks (and a double-click can still follow) the line keeps its look:
    // a name appearing would move the word under the mouse before the second click.
    const qint64 sinceRelease = QDateTime::currentMSecsSinceEpoch() - m_inlayReleasedAt;
    const int clickTime = QGuiApplication::styleHints()->mouseDoubleClickInterval();
    if (!inlayHintsOnAllLines() && (m_inlayMousePressed || sinceRelease < clickTime)) {
        if (!m_inlayUpdateQueued) {
            m_inlayUpdateQueued = true;
            QTimer::singleShot(int(std::max<qint64>(20, clickTime - sinceRelease)), this, [this] {
                m_inlayUpdateQueued = false;
                // A release that never came (a drag and drop takes it) must not stop them for good.
                if (m_inlayMousePressed && !(QGuiApplication::mouseButtons() & Qt::LeftButton))
                    m_inlayMousePressed = false;
                updateInlayHints();
            });
        }
        return;
    }
    std::vector<InlayHint> hints;
    qint64 lineStart = -1;
    FormatPlugin *format = formatAt(m_caret);
    // On every line the names are part of each line's layout; here only the caret's line.
    // A selection keeps them: hiding them would move the text under the mouse.
    if (format && m_settings.showInlayHints && !inlayHintsOnAllLines()) {
        const LineLayout layout = layoutAt(m_caret);
        lineStart = layout.start;
        const QByteArray line = m_document->read(layout.start, std::min<qint64>(layout.contentEnd - layout.start, 4096));
        const std::shared_ptr<const StructureTree> tree = m_structure->tree();
        InlayRequest request;
        request.tree = tree.get();
        request.lineStart = layout.start;
        request.line = line;
        request.caret = qsizetype(m_caret - layout.start);
        hints = format->inlayHints(request);
    }
    const auto same = [](const std::vector<InlayHint> &a, const std::vector<InlayHint> &b) {
        if (a.size() != b.size())
            return false;
        for (size_t i = 0; i < a.size(); ++i)
            if (a[i].offset != b[i].offset || a[i].text != b[i].text)
                return false;
        return true;
    };
    if (hints.empty() && m_inlays.empty())
        return;
    if (lineStart == m_inlayLineStart && same(hints, m_inlays))
        return;
    m_inlays = std::move(hints);
    m_inlayLineStart = m_inlays.empty() ? -1 : lineStart;
    invalidateLayouts();
    viewport()->update();
}

void EditorView::clearHoverMark()
{
    m_hoverLineStart = -1;
    if (m_hoverMarkStart < 0)
        return;
    m_hoverMarkStart = m_hoverMarkEnd = -1;
    viewport()->update();
}

void EditorView::leaveEvent(QEvent *event)
{
    clearHoverMark();
    if (!m_annotationHover.isEmpty()) {
        m_annotationHover.clear();
        viewport()->update();
    }
    if (m_hoverLink) {
        m_hoverLink.reset();
        viewport()->update();
    }
    QAbstractScrollArea::leaveEvent(event);
}

bool EditorView::formatRequestText(QByteArray &text, qint64 &base) const
{
    qint64 end = selectionEnd();
    // A selection of whole lines ends at the start of the next one: that line is not part of it.
    if (end > selectionStart() && lineStartAt(end) == end)
        --end;
    base = lineStartAt(selectionStart());
    const LineLayout last = layoutAt(end);
    const qint64 stop = last.contentEnd;
    if (stop - base > kMaxLayoutBytes || stop < base)
        return false;
    text = m_document->read(base, stop - base);
    return true;
}

QStringList EditorView::activeFormatCommands() const
{
    FormatPlugin *format = m_structure->format();
    QByteArray text;
    qint64 base = 0;
    if (!format || !formatRequestText(text, base))
        return {};
    FormatRequest request;
    request.text = text;
    request.selectionStart = selectionStart() - base;
    request.selectionEnd = std::min<qint64>(selectionEnd() - base, text.size());
    request.lineEnding = m_document->lineEnding() == Document::LineEnding::CRLF ? QByteArrayView("\r\n") : QByteArrayView("\n");
    return format->activeCommands(request);
}

bool EditorView::applyFormatCommand(const QString &id)
{
    FormatPlugin *format = m_structure->format();
    if (!format)
        return false;
    return editLines([format, &id](const FormatRequest &request) { return format->applyCommand(id, request); });
}

std::optional<QString> EditorView::previewFormatCommand(const QString &id) const
{
    FormatPlugin *format = m_structure->format();
    if (!format)
        return std::nullopt;
    // The same lines as editLineRange takes.
    qint64 end = selectionEnd();
    if (end > selectionStart() && lineStartAt(end) == end)
        --end;
    const qint64 base = lineStartAt(selectionStart());
    const qint64 stop = layoutAt(end).contentEnd;
    if (stop < base || stop - base > kMaxLayoutBytes)
        return std::nullopt;
    const QByteArray text = m_document->read(base, stop - base);
    FormatRequest request;
    request.text = text;
    request.selectionStart = std::clamp<qint64>(selectionStart() - base, 0, text.size());
    request.selectionEnd = std::clamp<qint64>(selectionEnd() - base, 0, text.size());
    request.lineEnding = m_document->lineEnding() == Document::LineEnding::CRLF ? QByteArrayView("\r\n") : QByteArrayView("\n");
    const std::optional<FormatEdit> edit = format->applyCommand(id, request);
    if (!edit)
        return std::nullopt;
    return decodeToString(edit->replacement, m_document->textEncoding());
}

bool EditorView::editLines(const std::function<std::optional<FormatEdit>(const FormatRequest &)> &command)
{
    return editLineRange(false, 0, command);
}

bool EditorView::selectionSpansLines() const
{
    qint64 end = selectionEnd();
    if (end > selectionStart() && lineStartAt(end) == end)
        --end;
    return lineStartAt(selectionStart()) != lineStartAt(end);
}

bool EditorView::editLineRange(bool wholeDocument, int extend,
                               const std::function<std::optional<FormatEdit>(const FormatRequest &)> &command)
{
    if (m_document->isReadOnly())
        return false;
    qint64 base = 0;
    qint64 stop = 0;
    if (wholeDocument) {
        // Up to the end of the last line with text: an empty line after a final line ending
        // is not one to sort or join.
        stop = m_document->size();
        if (stop > 0 && lineStartAt(stop) == stop)
            stop = layoutAt(stop - 1).contentEnd;
    } else {
        qint64 end = selectionEnd();
        // A selection of whole lines ends at the start of the next one: that line is not part of it.
        if (end > selectionStart() && lineStartAt(end) == end)
            --end;
        base = lineStartAt(selectionStart());
        stop = layoutAt(end).contentEnd;
        if (extend < 0 && base > 0)
            base = lineStartAt(base - 1);
        if (extend > 0) {
            const qint64 next = layoutAt(stop).next;
            if (next < m_document->size())
                stop = layoutAt(next).contentEnd;
        }
    }
    if (stop < base || stop - base > (wholeDocument ? kMaxLineOperationBytes : kMaxLayoutBytes))
        return false;
    const QByteArray text = m_document->read(base, stop - base);
    FormatRequest request;
    request.text = text;
    request.selectionStart = wholeDocument ? 0 : std::clamp<qint64>(selectionStart() - base, 0, text.size());
    request.selectionEnd = wholeDocument ? text.size() : std::clamp<qint64>(selectionEnd() - base, 0, text.size());
    request.lineEnding = m_document->lineEnding() == Document::LineEnding::CRLF ? QByteArrayView("\r\n") : QByteArrayView("\n");
    std::optional<FormatEdit> edit = command(request);
    if (!edit)
        return false;
    if (wholeDocument && !hasSelection()) {
        // The caret stays in its line and column (as far as the line still reaches).
        const qint64 caret = std::min<qint64>(m_caret, text.size());
        const qsizetype lineStart = text.lastIndexOf('\n', caret - 1) + 1;
        const qsizetype line = QByteArrayView(text).first(lineStart).count('\n');
        qsizetype newStart = 0;
        for (qsizetype i = 0; i < line && newStart >= 0; ++i) {
            const qsizetype newline = edit->replacement.indexOf('\n', newStart);
            newStart = newline < 0 ? -1 : newline + 1;
        }
        if (newStart < 0)
            newStart = edit->replacement.size();
        qsizetype newEnd = edit->replacement.indexOf('\n', newStart);
        if (newEnd < 0)
            newEnd = edit->replacement.size();
        if (newEnd > newStart && edit->replacement[newEnd - 1] == '\r')
            --newEnd;
        edit->selectionStart = edit->selectionEnd = std::min<qsizetype>(newStart + (caret - lineStart), newEnd);
    }
    if (edit->replacement != text) {
        m_document->breakUndoGroup();
        m_document->replaceChanged(base, text, edit->replacement);
        m_document->breakUndoGroup();
    }
    const bool forward = m_caret >= m_anchor;
    const qint64 start = base + std::clamp<qint64>(edit->selectionStart, 0, edit->replacement.size());
    const qint64 end = base + std::clamp<qint64>(edit->selectionEnd, 0, edit->replacement.size());
    setSelection(forward ? start : end, forward ? end : start);
    return true;
}

bool EditorView::lineOperation(LineAction action)
{
    bool wholeDocument = false;
    int extend = 0;
    switch (action) {
    case LineAction::MoveUp:
        extend = -1;
        break;
    case LineAction::MoveDown:
        extend = 1;
        break;
    case LineAction::Join:
        extend = selectionSpansLines() ? 0 : 1; // a single line: joined with the next one
        break;
    case LineAction::RemoveDuplicates:
        wholeDocument = !selectionSpansLines();
        break;
    case LineAction::TrimTrailing:
        wholeDocument = !hasSelection();
        break;
    case LineAction::Reverse:
        wholeDocument = !selectionSpansLines();
        break;
    case LineAction::Duplicate:
        break;
    }
    return editLineRange(wholeDocument, extend, [action](const FormatRequest &request) { return editLineBlock(request, action); });
}

bool EditorView::indentLines(bool outdent)
{
    const QByteArray unit = indentUnit();
    const int width = tabWidth();
    return editLineRange(false, 0, [&](const FormatRequest &request) { return shiftLines(request, unit, width, outdent); });
}

bool EditorView::deleteLines()
{
    if (m_document->isReadOnly() || m_document->size() == 0)
        return false;
    qint64 end = selectionEnd();
    if (end > selectionStart() && lineStartAt(end) == end)
        --end; // whole lines selected: the next one stays
    qint64 from = lineStartAt(selectionStart());
    const LineLayout last = layoutAt(end);
    qint64 to = last.hasEnding ? last.next : m_document->size();
    qint64 caret = from;
    if (!last.hasEnding && from > 0) { // the last line: the line break before it goes
        from = layoutAt(from - 1).contentEnd;
        caret = lineStartAt(from);
    }
    if (to <= from)
        return false;
    m_extraCursors.clear();
    m_document->breakUndoGroup();
    m_document->remove(from, to - from);
    m_document->breakUndoGroup();
    setSelection(caret, caret);
    return true;
}

bool EditorView::goToMatchingBracket(bool select)
{
    // A plain scan over the bytes (every format, also plain text), at most a few megabytes away.
    constexpr qint64 kReach = 4 * 1024 * 1024;
    const auto partner = [](char c) -> char {
        switch (c) {
        case '(': return ')';
        case '[': return ']';
        case '{': return '}';
        case ')': return '(';
        case ']': return '[';
        case '}': return '{';
        default: return 0;
        }
    };
    qint64 at = -1;
    for (const qint64 candidate : {m_caret, m_caret - 1}) {
        if (candidate >= 0 && candidate < m_document->size() && partner(m_document->read(candidate, 1).at(0))) {
            at = candidate;
            break;
        }
    }
    if (at < 0)
        return false;
    const char open = m_document->read(at, 1).at(0);
    const char close = partner(open);
    const bool forward = open == '(' || open == '[' || open == '{';
    const qint64 from = forward ? at + 1 : std::max<qint64>(0, at - kReach);
    const qint64 to = forward ? std::min(m_document->size(), at + 1 + kReach) : at;
    const QByteArray bytes = m_document->read(from, to - from);
    qint64 match = -1;
    int depth = 0;
    if (forward) {
        for (qsizetype i = 0; i < bytes.size() && match < 0; ++i) {
            if (bytes[i] == open)
                ++depth;
            else if (bytes[i] == close && depth-- == 0)
                match = from + i;
        }
    } else {
        for (qsizetype i = bytes.size() - 1; i >= 0 && match < 0; --i) {
            if (bytes[i] == open)
                ++depth;
            else if (bytes[i] == close && depth-- == 0)
                match = from + i;
        }
    }
    if (match < 0)
        return false;
    m_extraCursors.clear();
    if (select)
        setSelection(std::min(at, match), std::max(at, match) + 1);
    else
        setSelection(match, match);
    ensureCaretVisible();
    return true;
}

bool EditorView::moveSelectionTo(qint64 offset, bool copy)
{
    if (m_document->isReadOnly() || !hasSelection() || !m_extraCursors.empty())
        return false;
    const qint64 start = selectionStart();
    const qint64 end = selectionEnd();
    if (offset < 0 || offset > m_document->size() || (!copy && offset >= start && offset <= end))
        return false;
    const QByteArray bytes = m_document->read(start, end - start);
    qint64 target = offset;
    m_document->breakUndoGroup();
    m_document->beginCompoundEdit();
    if (!copy) {
        m_document->remove(start, end - start);
        if (target > start)
            target -= end - start;
    }
    m_document->insert(target, bytes);
    m_document->endCompoundEdit();
    m_document->breakUndoGroup();
    setSelection(target, target + bytes.size());
    return true;
}

bool EditorView::sortSelectedLines(bool descending)
{
    QCollator collator; // with numbers by value: "Datei2" before "Datei10"
    // Each line decoded once, not at every comparison.
    QHash<QByteArray, QString> decoded;
    const auto textOf = [this, &decoded](QByteArrayView bytes) -> QString { // a copy: inserting may rehash
        const QByteArray key = bytes.toByteArray();
        auto it = decoded.find(key);
        if (it == decoded.end())
            it = decoded.insert(key, decodeToString(key, m_document->textEncoding()));
        return *it;
    };
    const auto less = [&](QByteArrayView a, QByteArrayView b) {
        const int order = naturalCompare(textOf(a), textOf(b), collator);
        return descending ? order > 0 : order < 0;
    };
    return editLineRange(!selectionSpansLines(), 0, [&less](const FormatRequest &request) { return sortLines(request, less); });
}

bool EditorView::convertTabs(TabConversion conversion, int width)
{
    if (width <= 0)
        width = tabWidth();
    const bool utf8 = m_document->textEncoding() == Encoding::Utf8;
    return editLineRange(!hasSelection(), 0, [=](const FormatRequest &request) {
        return wplus::convertTabs(request, conversion, width, utf8);
    });
}

QUrl EditorView::webLinkFor(const QString &target) const
{
    if (!m_linkBase.isValid() || target.startsWith(QLatin1Char('#')))
        return {};
    const QUrl relative(target);
    if (relative.scheme().size() > 1) // a link of its own (http:, mailto:, ...)
        return {};
    const QUrl resolved = m_linkBase.resolved(relative);
    return isWebLink(resolved) ? resolved : QUrl();
}

bool EditorView::isWebLink(const QUrl &url)
{
    const QString scheme = url.scheme().toLower();
    return (scheme == QLatin1String("http") || scheme == QLatin1String("https") || scheme == QLatin1String("ftp")
            || scheme == QLatin1String("ftps") || scheme == QLatin1String("sftp"))
           && !url.host().isEmpty();
}

std::optional<EditorView::Link> EditorView::linkAtOffset(qint64 offset) const
{
    if (!m_settings.clickableLinks)
        return std::nullopt;
    const LineLayout layout = layoutAt(offset);
    if (m_structure->format()) {
        const auto span = m_structure->format()->linkAt(layout.bytes, offset - layout.start);
        if (span && offset >= layout.start + span->start && offset < layout.start + span->start + span->length)
            return Link{layout.start + span->start, layout.start + span->start + span->length, span->target};
    }
    if (!m_settings.linkUrls)
        return std::nullopt;
    // Web addresses in any text (logs, comments, plain text). The addresses are ASCII, so the
    // bytes are matched as Latin-1: offsets stay byte offsets.
    static const QRegularExpression url(QStringLiteral(R"((?:https?|ftp)://[^\s<>"'`{}|\\^]+|mailto:[^\s<>"'`]+@[^\s<>"'`]+|file:///[^\s<>"'`]+)"),
                                        QRegularExpression::CaseInsensitiveOption);
    const QString line = QString::fromLatin1(layout.bytes);
    const qint64 at = offset - layout.start;
    for (QRegularExpressionMatchIterator it = url.globalMatch(line); it.hasNext();) {
        const QRegularExpressionMatch match = it.next();
        QString target = match.captured();
        // Punctuation at the end belongs to the sentence ("see https://x.org.", "(https://x.org)").
        while (!target.isEmpty() && QStringLiteral(".,;:!?)]'").contains(target.back())
               && !(target.back() == QLatin1Char(')') && target.count(QLatin1Char('(')) >= target.count(QLatin1Char(')'))))
            target.chop(1);
        const qint64 start = match.capturedStart();
        if (at >= start && at < start + target.size())
            return Link{layout.start + start, layout.start + start + target.size(), target};
        if (start > at)
            break;
    }
    return std::nullopt;
}

std::optional<EditorView::Link> EditorView::definitionAt(qint64 offset) const
{
    FormatPlugin *format = formatAt(offset + 1);
    if (!format || offset < 0 || offset >= m_document->size())
        return std::nullopt;
    const LineLayout layout = layoutAt(offset);
    const QByteArray line = m_document->read(layout.start, std::min<qint64>(layout.contentEnd - layout.start, 8192));
    const std::shared_ptr<const StructureTree> tree = m_structure->tree();
    HoverRequest request;
    request.tree = tree.get();
    request.offset = offset;
    request.lineStart = layout.start;
    request.line = line;
    request.documentSize = m_document->size();
    request.read = [this](qint64 from, qint64 length) { return m_document->read(from, length); };
    request.filePath = m_document->filePath();
    const std::optional<DefinitionTarget> target = format->definitionAt(request);
    if (!target || target->offset < 0 || target->offset > m_document->size())
        return std::nullopt;
    Link link;
    link.start = target->wordStart;
    link.end = target->wordEnd;
    link.definition = target->offset;
    link.definitionLength = target->length;
    return link;
}

bool EditorView::goToDefinition(qint64 offset)
{
    const std::optional<Link> link = definitionAt(offset);
    if (!link)
        return false;
    m_hoverLink.reset();
    setSelection(link->definition, link->definition + link->definitionLength);
    ensureCaretVisible();
    viewport()->update();
    return true;
}

void EditorView::openLink(const QString &target)
{
    if (target.startsWith(QLatin1Char('#'))) {
        // A heading of this document: its text in the form GitHub uses for anchors.
        const auto tree = m_structure->tree();
        if (!tree)
            return;
        const QString wanted = target.mid(1).toLower();
        for (const StructureNode &node : tree->nodes) {
            if (node.kind != StructureNode::Kind::Section || node.nameStart < 0)
                continue;
            QString slug = decodeToString(m_document->read(node.nameStart, node.nameLength), m_document->textEncoding())
                               .toLower()
                               .trimmed();
            slug.replace(QLatin1Char(' '), QLatin1Char('-'));
            slug.remove(QRegularExpression(QStringLiteral("[^\\p{L}\\p{N}_-]")));
            if (slug == wanted) {
                setSelection(node.start, node.start);
                setTop(node.start, 0);
                return;
            }
        }
        // Or a name the format defined, e.g. a Markdown footnote "#^1".
        for (const Symbol &symbol : tree->symbols) {
            if (symbol.name == target.mid(1)) {
                setSelection(symbol.offset, symbol.offset);
                ensureCaretVisible();
                return;
            }
        }
        return;
    }
    if (const QUrl web = webLinkFor(target); web.isValid()) { // a page from the web: its neighbours, in w+ too
        emit linkSourceRequested(web);
        return;
    }
    const QUrl url(target);
    if (url.scheme().size() > 1) { // http:, mailto:, ... (not a drive letter)
        emit linkActivated(url);
        return;
    }
    QUrl file = QUrl::fromLocalFile(resolvePath(target));
    if (const QString heading = target.section(QLatin1Char('#'), 1); !heading.isEmpty())
        file.setFragment(heading); // "other.md#usage": the window goes to that heading
    emit linkActivated(file);
}

void EditorView::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return;
    m_dragPending = false;
    m_doubleClickAt = QDateTime::currentMSecsSinceEpoch();
    m_doubleClickPoint = event->position().toPoint();
    const auto [start, end] = wordRangeAt(offsetAtPoint(event->position().toPoint()));
    if (start == end)
        return;
    m_anchor = start;
    moveCaret(end, true);
}

// Text dragged onto the editor: from this view, another view or another
// program. Files (URLs) are left to the window, which opens them.
void EditorView::dragEnterEvent(QDragEnterEvent *event)
{
    if (m_document->isReadOnly() || event->mimeData()->hasUrls() || !event->mimeData()->hasText()) {
        event->ignore();
        return;
    }
    event->acceptProposedAction();
}

void EditorView::dragMoveEvent(QDragMoveEvent *event)
{
    if (m_document->isReadOnly() || event->mimeData()->hasUrls() || !event->mimeData()->hasText()) {
        event->ignore();
        return;
    }
    const qint64 offset = offsetAtPoint(event->position().toPoint());
    const auto *source = qobject_cast<EditorView *>(event->source());
    const bool ownText = source && source->document() == m_document && source->hasSelection()
                         && offset >= source->selectionStart() && offset <= source->selectionEnd();
    if (offset != m_dropCaret) {
        m_dropCaret = ownText ? -1 : offset;
        viewport()->update();
    }
    if (ownText)
        event->ignore(); // into the dragged text itself
    else
        event->acceptProposedAction();
}

void EditorView::dragLeaveEvent(QDragLeaveEvent *event)
{
    m_dropCaret = -1;
    viewport()->update();
    QAbstractScrollArea::dragLeaveEvent(event);
}

void EditorView::dropEvent(QDropEvent *event)
{
    m_dropCaret = -1;
    viewport()->update();
    if (m_document->isReadOnly() || event->mimeData()->hasUrls() || !event->mimeData()->hasText()) {
        event->ignore();
        return;
    }
    const qint64 offset = offsetAtPoint(event->position().toPoint());
    const bool copy = event->dropAction() == Qt::CopyAction || (event->modifiers() & Qt::ControlModifier);
    auto *source = qobject_cast<EditorView *>(event->source());
    if (source && source->document() == m_document) {
        // The same document (also the other half of a split editor): the bytes move as they are.
        const qint64 start = source->selectionStart();
        const qint64 end = source->selectionEnd();
        m_extraCursors.clear();
        setSelection(start, end);
        if (moveSelectionTo(offset, copy)) {
            source->m_dropDone = true;
            event->setDropAction(copy ? Qt::CopyAction : Qt::MoveAction);
            event->accept();
            setFocus();
        } else {
            event->ignore();
        }
        return;
    }
    m_extraCursors.clear();
    setSelection(offset, offset);
    const qint64 before = m_document->size();
    pasteText(event->mimeData()->text());
    setSelection(offset, offset + m_document->size() - before);
    event->setDropAction(copy ? Qt::CopyAction : Qt::MoveAction);
    event->accept();
    setFocus();
}

std::pair<qint64, qint64> EditorView::wordRangeAt(qint64 position) const
{
    const LineLayout layout = layoutAt(position);
    const int count = int(layout.units.size());
    if (count == 0)
        return {position, position};
    const int index = std::min(unitIndexAt(layout, position), count - 1);
    const CharClass selected = charClass(layout.units[size_t(index)]);
    int first = index;
    int last = index + 1;
    while (first > 0 && charClass(layout.units[size_t(first) - 1]) == selected)
        --first;
    while (last < count && charClass(layout.units[size_t(last)]) == selected)
        ++last;
    return {boundaryOffset(layout, snapToCharacter(layout, first, false)),
            boundaryOffset(layout, snapToCharacter(layout, last, true))};
}

void EditorView::wheelEvent(QWheelEvent *event)
{
    if (event->modifiers() & Qt::ControlModifier) {
        const int delta = event->angleDelta().y();
        if (delta != 0)
            emit zoomRequested(delta > 0 ? 1 : -1);
        event->accept();
        return;
    }
    // Vertical scrolling goes by visual rows when lines can have several.
    const int delta = event->angleDelta().y();
    if (delta != 0 && !(event->modifiers() & Qt::ShiftModifier)) {
        m_wheelRemainder += delta;
        const int steps = m_wheelRemainder / 120;
        m_wheelRemainder %= 120;
        if (steps != 0)
            scrollRows(-steps * QGuiApplication::styleHints()->wheelScrollLines());
        event->accept();
        return;
    }
    QAbstractScrollArea::wheelEvent(event);
}

bool EditorView::readingKey(QKeyEvent *event)
{
    if (event->matches(QKeySequence::Copy) || event->matches(QKeySequence::SelectAll))
        return false; // the normal handling
    const bool control = event->modifiers() & Qt::ControlModifier;
    const int page = std::max(1, viewport()->height() / std::max(1, m_lineHeight) - 2);
    switch (event->key()) {
    case Qt::Key_Up:
        scrollRows(-1);
        return true;
    case Qt::Key_Down:
        scrollRows(1);
        return true;
    case Qt::Key_PageUp:
        scrollRows(-page);
        return true;
    case Qt::Key_PageDown:
        scrollRows(page);
        return true;
    case Qt::Key_Space:
        if (control)
            break;
        scrollRows(event->modifiers() & Qt::ShiftModifier ? -page : page);
        return true;
    case Qt::Key_Left:
    case Qt::Key_Right:
        horizontalScrollBar()->triggerAction(event->key() == Qt::Key_Left ? QAbstractSlider::SliderSingleStepSub
                                                                           : QAbstractSlider::SliderSingleStepAdd);
        return true;
    case Qt::Key_Home:
        setSelection(0, 0);
        setTop(0, 0);
        return true;
    case Qt::Key_End:
        setSelection(m_document->size(), m_document->size());
        ensureCaretVisible();
        return true;
    default:
        break;
    }
    event->ignore(); // nothing is typed; the window's shortcuts still work
    return true;
}

void EditorView::scrollRows(int rows)
{
    qint64 start = m_topStart;
    LineLayout layout = layoutAt(start);
    int row = std::min(m_topRow, layout.rowCount() - 1);
    int pixel = m_topPixel;
    // A row taller than a line (an image, a large heading) is passed in steps of one line
    // height, so the view does not jump by the whole image: stops at 0, h, 2h, ... while at
    // least half a line of the row stays below. Rows up to two lines high are passed at once.
    const int step = std::max(1, m_lineHeight);
    const auto hasStop = [step](int height, int pixel) { return height > 2 * step && pixel + step / 2 < height; };
    const auto lastStop = [step](int height) { return height > 2 * step ? (height - step / 2 - 1) / step * step : 0; };
    for (; rows > 0; --rows) {
        if (hasStop(rowHeight(layout, row), pixel + step)) {
            pixel += step;
        } else if (row + 1 < layout.rowCount()) {
            ++row;
            pixel = 0;
        } else if (const qint64 next = nextLineStart(layout); next >= 0) {
            layout = layoutAt(next);
            start = next;
            row = 0;
            pixel = 0;
        } else {
            break;
        }
    }
    for (; rows < 0; ++rows) {
        if (pixel > 0) {
            pixel = std::max(0, pixel - step);
        } else if (row > 0) {
            --row;
            pixel = lastStop(rowHeight(layout, row));
        } else if (const qint64 previous = previousLineStart(start); previous >= 0) {
            layout = layoutAt(previous);
            start = previous;
            row = layout.rowCount() - 1;
            pixel = lastStop(rowHeight(layout, row));
        } else {
            break;
        }
    }
    setTop(start, row, pixel);
}

void EditorView::focusInEvent(QFocusEvent *event)
{
    restartBlinking();
    viewport()->update();
    QAbstractScrollArea::focusInEvent(event);
}

void EditorView::focusOutEvent(QFocusEvent *event)
{
    hideCompletions();
    clearInlineSuggestion();
    m_blinkTimer.stop();
    viewport()->update();
    QAbstractScrollArea::focusOutEvent(event);
}

void EditorView::timerEvent(QTimerEvent *event)
{
    if (event->timerId() != m_blinkTimer.timerId())
        return QAbstractScrollArea::timerEvent(event);
    m_caretVisible = !m_caretVisible;
    viewport()->update();
}

void EditorView::resizeEvent(QResizeEvent *event)
{
    QAbstractScrollArea::resizeEvent(event);
    updateMinimapGeometry();
    if (m_settings.wrapMode == WrapMode::WindowWidth)
        m_widestLine = 0; // rows change with the width
    updateScrollBars();
    emit viewportChanged();
}

void EditorView::changeEvent(QEvent *event)
{
    QAbstractScrollArea::changeEvent(event);
    if (event->type() == QEvent::FontChange)
        updateMetrics();
}

void EditorView::scrollContentsBy(int, int)
{
    viewport()->update();
}

// ---------------------------------------------------------------- painting

EditorView::Occurrence EditorView::currentOccurrence() const
{
    if (!m_settings.highlightOccurrences)
        return {};
    const qint64 start = selectionStart();
    const qint64 end = selectionEnd();
    if (start == end || end - start > kMaxOccurrenceBytes)
        return {};
    const QByteArray needle = m_document->read(start, end - start);
    if (needle.contains('\n') || needle.contains('\r'))
        return {};

    bool onlySpace = true;
    bool onlyWord = true;
    for (const DisplayUnit &unit : decodeLine(needle, m_document->textEncoding())) {
        const CharClass c = charClass(unit);
        onlySpace = onlySpace && c == Space;
        onlyWord = onlyWord && c == Word;
    }
    if (onlySpace)
        return {};

    Occurrence occurrence{needle, false};
    if (onlyWord) {
        // A selected whole word only matches whole words; part of a word matches anywhere.
        const LineLayout layout = layoutAt(start);
        const int first = unitIndexAt(layout, start);
        const int last = unitIndexAt(layout, end);
        const bool wordBefore = first > 0 && charClass(layout.units[size_t(first) - 1]) == Word;
        const bool wordAfter = last < int(layout.units.size()) && charClass(layout.units[size_t(last)]) == Word;
        occurrence.wholeWord = !wordBefore && !wordAfter;
    }
    return occurrence;
}

void EditorView::paintRowBackground(QPainter &painter, const LineLayout &layout, int row, qreal originX, int y,
                                    const Occurrence &occurrence) const
{
    const bool lastRow = row + 1 == layout.rowCount();
    const qint64 rowStart = boundaryOffset(layout, layout.rowBegin(row));
    const qint64 rowEnd = lastRow ? layout.decodedEnd : boundaryOffset(layout, layout.rowEnd(row));

    // Occurrences of the selected text. Only this row's bytes are searched (and
    // without wrapping only its visible part), so a document made of nothing
    // but the selected text costs no more than one screen.
    if (!occurrence.needle.isEmpty() && rowEnd > rowStart) {
        const QByteArray &needle = occurrence.needle;
        qsizetype from = rowStart - layout.start;
        qsizetype to = rowEnd - layout.start;
        if (m_settings.wrapMode == WrapMode::Off) {
            const qreal left = horizontalScrollBar()->value();
            const qreal right = left + textAreaWidth();
            const auto begin = layout.x.begin() + layout.rowBegin(row);
            const auto end = layout.x.begin() + layout.rowEnd(row);
            const int firstUnit = std::max(layout.rowBegin(row), int(std::upper_bound(begin, end, left) - layout.x.begin()) - 1);
            const int lastUnit = int(std::upper_bound(begin, end, right) - layout.x.begin());
            from = layout.units[size_t(firstUnit)].byteOffset;
            if (lastUnit < layout.rowEnd(row))
                to = layout.units[size_t(lastUnit)].byteOffset;
        }
        qreal runStart = 0;
        qreal runEnd = -1;
        auto flush = [&] {
            if (runEnd > runStart)
                painter.fillRect(QRectF(originX + runStart, y, runEnd - runStart, rowHeight(layout, row)), m_theme.occurrence);
        };
        for (qsizetype match = layout.bytes.indexOf(needle, std::max<qsizetype>(0, from - needle.size() + 1));
             match >= 0 && match < to; match = layout.bytes.indexOf(needle, match + needle.size())) {
            const qsizetype matchEnd = match + needle.size();
            if (occurrence.wholeWord && (isWordByte(layout.bytes, match - 1) || isWordByte(layout.bytes, matchEnd)))
                continue;
            const qreal x1 = xInRow(layout, row, layout.start + match);
            const qreal x2 = xInRow(layout, row, layout.start + matchEnd);
            if (x1 <= runEnd) { // adjacent matches become one block
                runEnd = x2;
            } else {
                flush();
                runStart = x1;
                runEnd = x2;
            }
        }
        flush();
    }

    // Sections of a binary format: subtle colors, the field at the caret strong.
    if (m_binary && m_binary->structure() && m_settings.binarySections && rowEnd > rowStart) {
        const auto fill = [&](qint64 from, qint64 to, const QColor &color) {
            from = std::max(from, rowStart);
            to = std::min(to, rowEnd);
            if (to <= from)
                return;
            const qreal x1 = xInRow(layout, row, from);
            const qreal x2 = xInRow(layout, row, to);
            painter.fillRect(QRectF(originX + x1, y, x2 - x1, rowHeight(layout, row)), color);
        };
        for (const BinaryAnalysis::Segment &segment : m_binary->segmentsIn(rowStart, rowEnd))
            fill(segment.start, segment.end, m_theme.binaryColor(segment.category, false, segment.alternate));
        if (const int field = m_binary->fieldAt(m_caret); field >= 0) {
            const BinaryRegion &region = m_binary->structure()->regions[size_t(field)];
            fill(region.start, region.end, m_theme.binaryColor(m_binary->categoryOf(field), true));
        }
    }

    // Highlights (Edit → Highlight).
    if (rowEnd > rowStart || (lastRow && layout.contentEnd == layout.start)) {
        for (const TextHighlight &highlight : m_document->marks()->highlightsIn(rowStart, std::max(rowEnd, rowStart + 1))) {
            const qint64 from = std::max(highlight.start, rowStart);
            const qint64 to = std::min(highlight.end, rowEnd);
            if (to <= from)
                continue;
            const qreal x1 = xInRow(layout, row, from);
            const qreal x2 = xInRow(layout, row, to);
            painter.fillRect(QRectF(originX + x1, y, x2 - x1, rowHeight(layout, row)),
                             m_theme.highlight[size_t(highlight.style) % m_theme.highlight.size()]);
        }
        // Markers: any color, also printed.
        for (const TextNote *marker : m_document->marks()->markersIn(rowStart, std::max(rowEnd, rowStart + 1))) {
            const qint64 from = std::max(marker->start, rowStart);
            const qint64 to = std::min(marker->end, rowEnd);
            if (to <= from)
                continue;
            const qreal x1 = xInRow(layout, row, from);
            const qreal x2 = xInRow(layout, row, to);
            painter.fillRect(QRectF(originX + x1, y, x2 - x1, rowHeight(layout, row)), QColor::fromRgba(marker->color));
        }
        // Noted text.
        for (const TextNote *note : m_document->marks()->notesIn(rowStart, std::max(rowEnd, rowStart + 1))) {
            const qint64 from = std::max(note->start, rowStart);
            const qint64 to = std::min(note->end, rowEnd);
            if (to <= from)
                continue;
            const qreal x1 = xInRow(layout, row, from);
            const qreal x2 = xInRow(layout, row, to);
            painter.fillRect(QRectF(originX + x1, y, x2 - x1, rowHeight(layout, row)), m_theme.noteBackground);
        }
    }

    // Selection, of every cursor.
    const qint64 rowLimit = lastRow ? layout.next : rowEnd;
    const auto paintSelection = [&](qint64 selectionStart, qint64 selectionEnd) {
        if (selectionStart < selectionEnd && selectionStart < rowLimit && selectionEnd > rowStart) {
            const qreal x1 = selectionStart <= rowStart ? layout.rowIndent(row) : xInRow(layout, row, selectionStart);
            qreal x2 = selectionEnd >= rowEnd ? layout.rowWidth(row) : xInRow(layout, row, selectionEnd);
            if (lastRow && layout.hasEnding && selectionEnd > layout.contentEnd)
                x2 += m_spaceWidth; // the line ending is selected too
            painter.fillRect(QRectF(originX + x1, y, x2 - x1, rowHeight(layout, row)), m_theme.selection);
        }
    };
    paintSelection(selectionStart(), selectionEnd());
    for (const MultiCursor &cursor : m_extraCursors)
        paintSelection(cursor.start(), cursor.end());
}

void EditorView::setPointer(std::optional<Pointer> pointer)
{
    if (pointer) {
        const qint64 size = m_document->size();
        pointer->start = std::clamp<qint64>(pointer->start, 0, size);
        pointer->end = std::clamp<qint64>(pointer->end, pointer->start, size);
    }
    m_pointer = std::move(pointer);
    m_pointerNote = {};
    if (m_pointer) {
        // Into view, a few lines above it, when its line is known (huge files: not yet indexed).
        const qint64 line = m_document->lineOfOffset(m_pointer->start);
        const qint64 first = firstVisibleLine();
        if (line >= 0 && (first < 0 || line < first + 1 || line >= first + std::max<qint64>(1, m_visibleLines) - 2))
            scrollToLine(std::max<qint64>(0, line - 3));
    }
    viewport()->update();
}

void EditorView::paintPointer(QPainter &painter, const std::vector<QRectF> &rows) const
{
    m_pointerNote = {};
    if (!m_pointer || rows.empty())
        return;
    const bool dark = m_theme.background.lightness() < 128;
    const QColor accent = dark ? QColor(0xFF, 0xB0, 0x40) : QColor(0xE0, 0x6C, 0x00);
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    for (const QRectF &box : rows) {
        QColor fill = accent;
        fill.setAlpha(55);
        painter.fillRect(box, fill);
        painter.setPen(QPen(accent, 2));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(box.adjusted(-1, 0, 1, 0), 2, 2);
    }
    if (!m_pointer->note.isEmpty()) {
        QFont noteFont = font();
        noteFont.setPointSizeF(std::max(7.0, noteFont.pointSizeF() * 0.95));
        const QFontMetricsF metrics(noteFont);
        const qreal maxWidth = std::max<qreal>(120, std::min<qreal>(460, viewport()->width() - m_gutterWidth - 24));
        const QRectF textBox = metrics.boundingRect(QRectF(0, 0, maxWidth, 10000), Qt::TextWordWrap, m_pointer->note);
        const QSizeF size(textBox.width() + 16, textBox.height() + 10);
        const QRectF first = rows.front();
        const QRectF last = rows.back();
        // Above the range when there is room, else below it.
        qreal top = first.top() - size.height() - 6;
        if (top < 0)
            top = last.bottom() + 6;
        const qreal left = std::clamp<qreal>(first.left(), m_gutterWidth + 4, std::max<qreal>(m_gutterWidth + 4, viewport()->width() - size.width() - 4));
        const QRectF bubble(QPointF(left, top), size);
        painter.setPen(QPen(accent, 1.5));
        painter.setBrush(dark ? QColor(0x3A, 0x2E, 0x18) : QColor(0xFF, 0xF6, 0xE0));
        painter.drawRoundedRect(bubble, 5, 5);
        painter.setFont(noteFont);
        painter.setPen(dark ? QColor(0xF5, 0xEB, 0xD8) : QColor(0x30, 0x24, 0x10));
        painter.drawText(bubble.adjusted(8, 5, -8, -5), Qt::TextWordWrap, m_pointer->note);
        m_pointerNote = bubble.toAlignedRect();
    }
    painter.restore();
}

void EditorView::paintRowText(QPainter &painter, const LineLayout &layout, int row, qreal originX, int y) const
{
    const qreal baseline = y + rowBaseline(layout, row);
    const qreal visibleLeft = m_gutterWidth;
    const qreal visibleRight = viewport()->width();

    QString run;
    qreal runX = 0;
    qreal runEnd = 0;
    quint8 runColor = 0;
    quint8 runStyle = 0;
    quint8 runSize = 0;
    bool runHovered = false;
    auto flush = [&] {
        if (run.isEmpty())
            return;
        const qreal scale = headingScale(runSize);
        const QRectF band(originX + runX, baseline - m_ascent * scale + 1, runEnd - runX, m_lineHeight * scale - 2);
        if (runStyle & StyleCode)
            painter.fillRect(band, m_theme.codeBackground);
        if (runHovered)
            painter.fillRect(band, m_theme.linkHoverBackground);
        painter.setPen(runHovered ? m_theme.linkHover : unitColor(runColor));
        if (runStyle || runSize)
            painter.setFont(styledFont(runStyle, runSize));
        painter.drawText(QPointF(originX + runX, baseline), run);
        if (runStyle || runSize)
            painter.setFont(font());
        run.clear();
    };

    for (int i = layout.rowBegin(row); i < layout.rowEnd(row); ++i) {
        const DisplayUnit &unit = layout.units[size_t(i)];
        const qreal x = layout.x[size_t(i)];
        const qreal width = layout.advance[size_t(i)];
        if (originX + x > visibleRight)
            break;
        if (originX + x + width < visibleLeft)
            continue;
        const QRectF cell(originX + x, baseline - m_ascent, width, m_lineHeight);

        if (!layout.concealed.empty() && layout.concealed[size_t(i)] != 0) {
            flush();
            if (layout.concealed[size_t(i)] != 1) {
                for (const LayoutObject &object : layout.objects) {
                    if (object.first == i)
                        paintObject(painter, layout, object, row, originX, y);
                }
            }
            continue;
        }
        if (!layout.collapsed.empty() && layout.collapsed[size_t(i)] != 0) {
            flush();
            if (layout.collapsed[size_t(i)] == 1) {
                for (const auto &[unitIndex, text] : layout.placeholders) {
                    if (unitIndex != i)
                        continue;
                    const QRectF box(originX + x + m_spaceWidth / 2, y + 2, width - m_spaceWidth, m_lineHeight - 4);
                    painter.save();
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(m_theme.foldPlaceholder);
                    painter.setRenderHint(QPainter::Antialiasing);
                    painter.drawRoundedRect(box, 3, 3);
                    painter.setPen(m_theme.foldPlaceholderText);
                    painter.drawText(box, Qt::AlignCenter, text);
                    painter.restore();
                }
            }
            continue;
        }
        // Hidden by a display filter: drawn after the selection, so selecting does not reveal it.
        if (const quint8 hidden = layout.hidden.empty() ? 0 : layout.hidden[size_t(i)]) {
            flush();
            if (hidden == 2) {
                painter.fillRect(cell, m_theme.text);
            } else if (width > 0) {
                painter.setPen(m_theme.text);
                painter.drawText(cell, Qt::AlignCenter, QStringLiteral("*"));
            }
            continue;
        }

        switch (unit.kind) {
        case DisplayUnit::Kind::Text: {
            const quint8 color = layout.colors.empty() ? 0 : layout.colors[size_t(i)];
            const quint8 style = layout.styles.empty() ? 0 : layout.styles[size_t(i)];
            const quint8 size = layout.sizes.empty() ? 0 : layout.sizes[size_t(i)];
            const qint64 offset = layout.start + unit.byteOffset;
            const bool hovered = m_hoverLink && offset >= m_hoverLink->start && offset < m_hoverLink->end;
            // A gap (a parameter name or the inline preview in between) starts a new run.
            if (!run.isEmpty() && (color != runColor || style != runStyle || size != runSize || hovered != runHovered
                                   || std::abs(x - runEnd) > 0.5))
                flush();
            if (run.isEmpty()) {
                runX = x;
                runColor = color;
                runStyle = style;
                runSize = size;
                runHovered = hovered;
            }
            runEnd = x + width;
            appendCodePoint(run, unit.codePoint);
            if (m_settings.showWhitespace && unit.codePoint == U' ') {
                flush();
                painter.setPen(m_theme.whitespace);
                painter.drawText(cell, Qt::AlignCenter, QStringLiteral("·"));
            }
            break;
        }
        case DisplayUnit::Kind::Tab:
            flush();
            if (m_settings.showWhitespace) {
                painter.setPen(m_theme.whitespace);
                painter.drawText(cell.adjusted(1, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("→"));
            }
            break;
        case DisplayUnit::Kind::Control:
        case DisplayUnit::Kind::Invalid: {
            flush();
            if (width <= 0) // hidden control character
                break;
            // Every NUL, xE4, ... box looks the same: drawn once, then copied. Selected
            // boxes take the selection's color, or they would hide it (a binary file is mostly boxes).
            const QRectF box = cell.adjusted(1, 2, -1, -2);
            const qreal ratio = painter.device()->devicePixelRatioF();
            const qint64 offset = layout.start + unit.byteOffset;
            const bool selected = offset >= selectionStart() && offset < selectionEnd();
            const quint64 key = (quint64(selected) << 9 | quint64(unit.kind == DisplayUnit::Kind::Invalid) << 8 | unit.byte) << 32
                                | quint64(qRound(box.width() * 4)) << 16 | quint64(qRound(box.height() * 4));
            if (m_printing) { // on paper drawn as shapes and text, so it stays sharp at the printer's resolution
                painter.save();
                painter.setPen(Qt::NoPen);
                painter.setBrush(m_theme.controlBackground);
                painter.drawRoundedRect(box, 2, 2);
                painter.setPen(m_theme.controlText);
                painter.setFont(m_controlFont);
                painter.drawText(box, Qt::AlignCenter, unitLabel(unit));
                painter.restore();
                break;
            }
            auto it = m_controlBoxes.find(key);
            if (it == m_controlBoxes.end()) {
                QPixmap pixmap((box.size() * ratio).toSize());
                pixmap.setDevicePixelRatio(ratio);
                pixmap.fill(Qt::transparent);
                QPainter boxPainter(&pixmap);
                boxPainter.setRenderHints(painter.renderHints());
                boxPainter.setPen(Qt::NoPen);
                boxPainter.setBrush(selected ? m_theme.selection.darker(135) : m_theme.controlBackground);
                const QRectF area(QPointF(0, 0), box.size());
                boxPainter.drawRoundedRect(area, 2, 2);
                boxPainter.setPen(selected ? m_theme.text : m_theme.controlText);
                boxPainter.setFont(m_controlFont);
                boxPainter.drawText(area, Qt::AlignCenter, unitLabel(unit));
                boxPainter.end();
                it = m_controlBoxes.insert(key, pixmap);
            }
            painter.drawPixmap(box.topLeft(), *it);
            break;
        }
        }
    }
    flush();

    for (const LineLayout::Inlay &inlay : layout.inlays) {
        if (inlay.row != row)
            continue;
        flush();
        painter.save();
        if (inlay.color.isValid()) { // a color swatch: a checkerboard shows through alpha
            const qreal top = y + rowBaseline(layout, row) - m_ascent + (m_lineHeight - inlay.width) / 2;
            const QRectF swatch(originX + inlay.x + 1, top, inlay.width, inlay.width);
            if (inlay.color.alpha() < 255) {
                const qreal half = inlay.width / 2;
                painter.fillRect(swatch, Qt::white);
                painter.fillRect(QRectF(swatch.left(), swatch.top(), half, half), QColor(190, 190, 190));
                painter.fillRect(QRectF(swatch.left() + half, swatch.top() + half, half, half), QColor(190, 190, 190));
            }
            painter.fillRect(swatch, inlay.color);
            QColor border = m_theme.text;
            border.setAlpha(110);
            painter.setPen(QPen(border, 1));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(swatch.adjusted(0.5, 0.5, -0.5, -0.5));
            painter.restore();
            continue;
        }
        const QRectF box(originX + inlay.x, y + 2, inlay.width, rowHeight(layout, row) - 4);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(m_theme.foldPlaceholder);
        painter.drawRoundedRect(box, 3, 3);
        painter.setFont(inlayFont());
        painter.setPen(m_theme.foldPlaceholderText);
        painter.drawText(box, Qt::AlignCenter, inlay.text);
        painter.restore();
    }

    if (row == layout.ghostRow) {
        flush();
        QFont italic = font();
        italic.setItalic(true);
        painter.save();
        painter.setFont(italic);
        painter.setPen(m_theme.lineNumber); // grey
        painter.drawText(QPointF(originX + layout.ghostX, baseline), m_ghostText);
        painter.restore();
    }

    if (m_settings.showLineEndings && layout.hasEnding && row + 1 == layout.rowCount()) {
        painter.setPen(m_theme.whitespace);
        painter.drawText(QPointF(originX + layout.rowWidth(row) + 2, baseline), QStringLiteral("↵"));
    }

    // Headings of level 1 and 2 get a line underneath, like on GitHub.
    if (layout.headingRule && row + 1 == layout.rowCount()) {
        const qreal lineY = y + rowHeight(layout, row) - 2.5;
        painter.fillRect(QRectF(originX + layout.rowIndent(row), lineY, viewport()->width() - originX - layout.rowIndent(row) - 8, 1),
                         m_theme.rule);
    }
}

void EditorView::paintObject(QPainter &painter, const LineLayout &layout, const LayoutObject &object, int row,
                             qreal originX, int y) const
{
    const int height = rowHeight(layout, row);
    const qreal left = originX + layout.x[size_t(object.first)];
    const int last = object.last - 1;
    const qreal right = originX + layout.x[size_t(last)] + layout.advance[size_t(last)];
    const qreal textTop = y + rowBaseline(layout, row) - m_ascent; // the band of normal sized text
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    switch (object.object.kind) {
    case InlineObject::Kind::Image: {
        const QRectF rect(left + 2, y + height - 3 - object.size.height(), object.size.width(), object.size.height());
        const ImageCache::Entry *entry = object.path.isEmpty() ? nullptr : &ImageCache::instance().lookup(object.path);
        if (entry && entry->state == ImageCache::State::Ready) {
            painter.setRenderHint(QPainter::SmoothPixmapTransform);
            painter.drawImage(rect, entry->image);
        } else {
            // Loading, missing or from the web: a box with the alternative text.
            painter.setPen(QPen(m_theme.markup, 1, Qt::DashLine));
            painter.setBrush(m_theme.codeBackground);
            painter.drawRoundedRect(rect.adjusted(0.5, 0.5, -0.5, -0.5), 3, 3);
            const bool failed = !entry || entry->state == ImageCache::State::Failed;
            const QString label = (failed ? QStringLiteral("⚠ ") : QStringLiteral("⋯ "))
                                  + (object.object.text.isEmpty() ? QFileInfo(object.object.source).fileName()
                                                                  : object.object.text);
            painter.setPen(m_theme.quote);
            painter.drawText(rect.adjusted(6, 0, -4, 0), Qt::AlignLeft | Qt::AlignVCenter,
                             QFontMetricsF(font()).elidedText(label, Qt::ElideRight, rect.width() - 10));
        }
        if (m_selectedImage == object.offset || m_resizeImage == object.offset) {
            painter.setPen(QPen(m_theme.link, 2));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(rect.adjusted(-1, -1, 1, 1));
            painter.setBrush(m_theme.link);
            painter.drawRect(QRectF(rect.right() - 4, rect.bottom() - 4, 8, 8)); // the resize handle
        }
        break;
    }
    case InlineObject::Kind::Checkbox: {
        const qreal size = std::min<qreal>(m_lineHeight * 0.75, right - left - 2);
        const QRectF box((left + right - size) / 2, textTop + (m_lineHeight - size) / 2, size, size);
        if (object.object.checked) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(m_theme.link);
            painter.drawRoundedRect(box, 3, 3);
            QPainterPath check;
            check.moveTo(box.left() + size * 0.22, box.top() + size * 0.52);
            check.lineTo(box.left() + size * 0.42, box.top() + size * 0.72);
            check.lineTo(box.left() + size * 0.78, box.top() + size * 0.3);
            painter.setPen(QPen(m_theme.background, std::max<qreal>(1.5, size / 7), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(check);
        } else {
            painter.setPen(QPen(m_theme.quote, 1.2));
            painter.setBrush(m_theme.background);
            painter.drawRoundedRect(box.adjusted(0.5, 0.5, -0.5, -0.5), 3, 3);
        }
        break;
    }
    case InlineObject::Kind::Bullet: {
        const qreal radius = std::max<qreal>(2, m_lineHeight * 0.13);
        painter.setPen(Qt::NoPen);
        painter.setBrush(m_theme.text);
        painter.drawEllipse(QPointF((left + right) / 2, textTop + m_lineHeight / 2.0), radius, radius);
        break;
    }
    case InlineObject::Kind::Rule:
        painter.fillRect(QRectF(originX + layout.rowIndent(row), y + height / 2.0 - 1,
                                viewport()->width() - originX - layout.rowIndent(row) - 8, 2),
                         m_theme.rule);
        break;
    case InlineObject::Kind::Text:
        painter.setPen(m_theme.text);
        painter.drawText(QPointF(left, y + rowBaseline(layout, row)), object.object.text);
        break;
    case InlineObject::Kind::Contents: {
        // A box with one line per heading, indented by its depth.
        const QRectF rect(left + 2, y + height - 3 - object.size.height(), object.size.width(), object.size.height());
        painter.setPen(QPen(m_theme.rule, 1));
        painter.setBrush(m_theme.codeBackground);
        painter.drawRoundedRect(rect.adjusted(0.5, 0.5, -0.5, -0.5), 3, 3);
        painter.setRenderHint(QPainter::Antialiasing, false);
        const QFontMetricsF metrics(font());
        if (object.entries.empty()) {
            painter.setPen(m_theme.quote);
            painter.drawText(QPointF(rect.left() + 12, rect.top() + 6 + m_ascent), tr("No headings"));
        }
        for (size_t i = 0; i < object.entries.size(); ++i) {
            const LayoutObject::Entry &entry = object.entries[i];
            const qreal x = rect.left() + 12 + entry.depth * m_lineHeight * 1.2;
            const qreal baseline = rect.top() + 6 + qreal(i) * m_lineHeight + m_ascent;
            const QString text = metrics.elidedText(entry.text, Qt::ElideRight, std::max<qreal>(8, rect.right() - 8 - x));
            QFont entryFont = font();
            entryFont.setUnderline(!m_printing && entry.offset == m_hoverEntry);
            painter.setFont(entryFont);
            painter.setPen(m_theme.link);
            painter.drawText(QPointF(x, baseline), text);
        }
        break;
    }
    }
    painter.restore();
}

QColor EditorView::unitColor(quint8 code) const
{
    if (code == 0)
        return m_theme.text;
    if (code >= kBracketColor)
        return m_theme.bracketDepth[size_t(code - kBracketColor) % m_theme.bracketDepth.size()];
    return m_theme.tokenColor(TokenKind(code - 1));
}

void EditorView::paintBlock(QPainter &painter, const LineLayout &layout, int row, qreal originX, int y, qint64 start,
                            qint64 end, bool brackets, bool closed) const
{
    const bool lastRow = row + 1 == layout.rowCount();
    const qint64 rowStart = boundaryOffset(layout, layout.rowBegin(row));
    const qint64 rowEnd = lastRow ? layout.decodedEnd : boundaryOffset(layout, layout.rowEnd(row));
    const qint64 rowLimit = lastRow ? layout.next : rowEnd;
    if (end <= rowStart || start >= rowLimit)
        return;
    if (!brackets) {
        // A block that began before this row is tinted from the left edge (also below a hanging indent).
        const qreal x1 = start < rowStart ? 0 : start == rowStart ? layout.rowIndent(row) : xInRow(layout, row, start);
        const qreal x2 = end >= rowLimit ? viewport()->width() - originX : xInRow(layout, row, end);
        painter.fillRect(QRectF(originX + x1, y, x2 - x1, rowHeight(layout, row)), m_theme.blockBackground);
        return;
    }
    for (const qint64 position : {start, closed ? end - 1 : qint64(-1)}) {
        if (position < rowStart || position >= rowEnd)
            continue;
        // Only real brackets: blocks made by indentation (YAML) or headings have none.
        if (!QByteArrayView("{}[]()<>").contains(layout.bytes.at(position - layout.start)))
            continue;
        const qreal x1 = xInRow(layout, row, position);
        const qreal x2 = xInRow(layout, row, position + 1);
        painter.fillRect(QRectF(originX + x1, y, x2 - x1, rowHeight(layout, row)), m_theme.blockBracket);
    }
}

bool EditorView::isShown(const SyntaxError &error) const
{
    return error.severity != SyntaxError::Severity::Hint || m_settings.showHints;
}

void EditorView::setSpellService(SpellService *checker)
{
    if (m_spell == checker)
        return;
    disconnect(m_spellConnection);
    m_spell = checker;
    if (checker) {
        // New results only change the lines' marks; a change of languages or options also
        // the words a line has.
        m_spellConnection = connect(checker, &SpellService::checked, this, [this] {
            invalidateLayouts();
            viewport()->update();
        });
    }
    invalidateLayouts();
    viewport()->update();
}

void EditorView::checkSpellingIn(qint64 start, qint64 end, const QString &language)
{
    start = std::clamp<qint64>(start, 0, m_document->size());
    end = std::clamp<qint64>(end, start, m_document->size());
    if (start == end || language.isEmpty())
        return;
    // A new range replaces what it overlaps.
    std::erase_if(m_spellRanges, [&](const SpellRange &range) { return range.start < end && range.end > start; });
    m_spellRanges.push_back({start, end, language});
    if (!m_spellRangesConnection) {
        // The ranges follow the text: they move with edits before them and grow or shrink with
        // edits inside.
        m_spellRangesConnection = connect(m_document, &Document::textEdited, this,
                                          [this](qint64 position, qint64 removed, qint64 inserted, qint64) {
            const qint64 delta = inserted - removed;
            for (SpellRange &range : m_spellRanges) {
                if (position >= range.end)
                    continue;
                if (position + removed <= range.start) {
                    range.start += delta;
                    range.end += delta;
                } else {
                    range.start = std::min(range.start, position);
                    range.end = std::max(position + inserted, range.end + delta);
                }
            }
            std::erase_if(m_spellRanges, [](const SpellRange &range) { return range.end <= range.start; });
        });
    }
    invalidateLayouts();
    viewport()->update();
}

void EditorView::clearSpellingRanges()
{
    m_spellRanges.clear();
    invalidateLayouts();
    viewport()->update();
}

SpellService::State EditorView::spellState(const SpellWord &word) const
{
    if (!m_spell)
        return SpellService::State::Right;
    return word.language.isEmpty() ? m_spell->state(word.text) : m_spell->stateIn(word.text, word.language);
}

bool EditorView::isSpellChecked(const LineLayout &layout, const SpellWord &word) const
{
    // Code (a code block of the tree or a code span) is never checked, unless it was selected
    // and checked by hand.
    if (!layout.styles.empty() && word.language.isEmpty()) {
        const int unit = unitIndexAt(layout, layout.start + word.start);
        if (unit >= 0 && unit < int(layout.styles.size()) && (layout.styles[size_t(unit)] & StyleCode))
            return false;
    }
    // The word being typed is not marked until the caret leaves it.
    const qint64 from = layout.start + word.start;
    if (hasFocus() && !hasSelection() && m_caret >= from && m_caret <= from + word.length)
        return false;
    return true;
}

void EditorView::paintSpelling(QPainter &painter, const LineLayout &layout, int row, qreal originX, int y) const
{
    if (!m_spell || (layout.spellWords.empty() && layout.grammarIssues.empty()))
        return;
    const bool lastRow = row + 1 == layout.rowCount();
    const qint64 rowStart = boundaryOffset(layout, layout.rowBegin(row));
    const qint64 rowEnd = lastRow ? layout.decodedEnd : boundaryOffset(layout, layout.rowEnd(row));
    const qreal bottom = y + rowHeight(layout, row) - 1.5;
    bool started = false;
    for (const SpellWord &word : layout.spellWords) {
        const qint64 from = layout.start + word.start;
        const qint64 to = from + word.length;
        if (to <= rowStart || from >= rowEnd || !isSpellChecked(layout, word))
            continue;
        if (spellState(word) != SpellService::State::Wrong)
            continue;
        if (!started) {
            painter.save();
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(m_theme.spelling, 1));
            started = true;
        }
        const qreal x1 = originX + xInRow(layout, row, std::max(from, rowStart));
        const qreal x2 = originX + xInRow(layout, row, std::min(to, rowEnd));
        QPainterPath path(QPointF(x1, bottom));
        bool up = true;
        for (qreal x = x1 + 2; x < x2 + 2; x += 2, up = !up)
            path.lineTo(std::min(x, x2), up ? bottom - 2 : bottom);
        painter.drawPath(path);
    }
    // Grammar: blue, not at the caret while typing.
    for (const GrammarIssue &issue : layout.grammarIssues) {
        const qint64 from = layout.start + issue.start;
        const qint64 to = from + std::max<qsizetype>(issue.length, 1);
        if (to <= rowStart || from >= rowEnd || (hasFocus() && !hasSelection() && m_caret >= from && m_caret <= to))
            continue;
        if (!started) {
            painter.save();
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setBrush(Qt::NoBrush);
            started = true;
        }
        painter.setPen(QPen(m_theme.grammar, 1));
        const qreal x1 = originX + xInRow(layout, row, std::max(from, rowStart));
        const qreal x2 = std::max(originX + xInRow(layout, row, std::min(to, rowEnd)), x1 + m_spaceWidth / 2);
        QPainterPath path(QPointF(x1, bottom));
        bool up = true;
        for (qreal x = x1 + 2; x < x2 + 2; x += 2, up = !up)
            path.lineTo(std::min(x, x2), up ? bottom - 2 : bottom);
        painter.drawPath(path);
    }
    if (started)
        painter.restore();
}

std::optional<GrammarIssue> EditorView::grammarAt(qint64 offset) const
{
    if (!m_spell)
        return std::nullopt;
    const LineLayout layout = layoutAt(offset);
    for (GrammarIssue issue : layout.grammarIssues) {
        const qint64 from = layout.start + issue.start;
        if (offset >= from && offset <= from + std::max<qsizetype>(issue.length, 1)) {
            issue.start = from;
            return issue;
        }
    }
    return std::nullopt;
}

std::optional<EditorView::Misspelling> EditorView::misspellingAt(qint64 offset) const
{
    if (!m_spell || !m_spell->isEnabled())
        return std::nullopt;
    const LineLayout layout = layoutAt(offset);
    for (const SpellWord &word : layout.spellWords) {
        const qint64 from = layout.start + word.start;
        const qint64 to = from + word.length;
        if (offset < from || offset > to)
            continue;
        if (spellState(word) == SpellService::State::Wrong)
            return Misspelling{from, to, word.text, word.language};
    }
    return std::nullopt;
}

// ---------------------------------------------------------------- CSV

void EditorView::setCsvHeader(std::optional<bool> header)
{
    if (header == m_csvHeader)
        return;
    m_csvHeader = header;
    invalidateLayouts();
    viewport()->update();
}

const BlockDecoration *EditorView::csvBlock() const
{
    if (!format() || format()->formatId() != QLatin1String("csv"))
        return nullptr;
    const auto tree = m_structure->tree();
    if (!tree)
        return nullptr;
    for (const BlockDecoration &block : tree->blocks)
        if (block.kind == BlockDecoration::Kind::Columns)
            return &block;
    return nullptr;
}

bool EditorView::csvHeaderShown() const
{
    if (m_csvHeader)
        return *m_csvHeader;
    const BlockDecoration *block = csvBlock();
    return block && block->headerBackground.isValid();
}

int EditorView::csvColumnAt(qint64 offset) const
{
    const BlockDecoration *block = csvBlock();
    if (!block || block->language.size() != 1)
        return -1;
    const qint64 lineNumber = m_document->lineOfOffset(offset);
    if (lineNumber < 0)
        return -1; // beyond the indexed part of a huge file
    const qint64 lineStart = m_document->lineStart(lineNumber);
    const QByteArray line = m_document->read(lineStart, std::min<qint64>(m_document->size() - lineStart, 1 << 20));
    const QByteArrayView text = QByteArrayView(line).first(line.indexOf('\n') < 0 ? line.size() : line.indexOf('\n'));
    const std::vector<csv::Field> fields = csv::splitLine(text, char(block->language[0].unicode()));
    const qint64 local = offset - lineStart;
    for (size_t c = 0; c < fields.size(); ++c)
        if (local >= fields[c].start && local <= fields[c].start + fields[c].length)
            return int(c);
    return -1;
}

// The header row stays at the top while the rows below it scroll by.
void EditorView::paintStickyHeader(QPainter &painter, qint64 firstLineStart, qreal originX) const
{
    const BlockDecoration *block = csvBlock();
    if (!block || !rendering() || !csvHeaderShown() || firstLineStart <= block->start)
        return;
    const LineLayout header = layoutLine(m_document->lineOfOffset(block->start));
    if (header.block != int(BlockDecoration::Kind::Columns))
        return; // the caret is in it: shown as written in its place
    painter.save();
    painter.fillRect(QRect(0, 0, viewport()->width(), m_lineHeight), m_theme.background);
    paintBlockDecoration(painter, header, 0, originX, 0, viewport()->width());
    paintRowText(painter, header, 0, originX, 0);
    painter.setPen(QPen(m_theme.foldPlaceholderText, 1));
    painter.drawLine(QPointF(0, m_lineHeight - 0.5), QPointF(viewport()->width(), m_lineHeight - 0.5));
    painter.fillRect(QRect(0, 0, m_gutterWidth, m_lineHeight), m_theme.gutterBackground);
    painter.restore();
}

std::vector<std::pair<QColor, int>> EditorView::documentColors(size_t max) const
{
    constexpr qint64 kScanned = 8 * 1024 * 1024;
    const QString id = format() ? format()->formatId() : QString();
    const bool css = id == QLatin1String("css");
    const QByteArray text = m_document->read(0, std::min(m_document->size(), kScanned));
    QHash<QRgb, int> counts;
    std::vector<QRgb> order; // first appearance, for equal counts
    for (qsizetype start = 0; start < text.size();) {
        qsizetype end = text.indexOf('\n', start);
        if (end < 0)
            end = text.size();
        for (const ColorLiteral &literal : findColorLiterals(QByteArrayView(text).sliced(start, end - start), css, 64)) {
            const QRgb key = literal.color.rgba(); // the same color in any notation
            if (!counts.contains(key))
                order.push_back(key);
            ++counts[key];
        }
        start = end + 1;
    }
    std::vector<std::pair<QColor, int>> out;
    for (const QRgb key : order)
        out.emplace_back(QColor::fromRgba(key), counts.value(key));
    std::stable_sort(out.begin(), out.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
    if (out.size() > max)
        out.resize(max);
    return out;
}

bool EditorView::gutterColorsShown() const
{
    // The formats where colors are written by hand: style sheets, web pages, their scripts.
    const FormatPlugin *f = format();
    if (!m_settings.gutterColors || !f)
        return false;
    const QString id = f->formatId();
    return id == QLatin1String("css") || id == QLatin1String("html") || id == QLatin1String("javascript")
           || id == QLatin1String("typescript");
}

// A click on the colors next to a line number: the picker for the color (a menu first when the
// line has several), written back in its notation.
void EditorView::editGutterColor(qint64 lineStart, const std::vector<ColorLiteral> &literals, const QPoint &globalPosition)
{
    if (literals.empty() || m_document->isReadOnly())
        return;
    ColorLiteral chosen = literals.front();
    if (literals.size() > 1) {
        QMenu menu(this);
        for (size_t i = 0; i < literals.size(); ++i) {
            QPixmap swatch(14, 14);
            swatch.fill(literals[i].color);
            const QByteArray text = m_document->read(lineStart + literals[i].start, literals[i].length);
            menu.addAction(QIcon(swatch), QString::fromLatin1(text))->setData(int(i));
        }
        const QAction *picked = menu.exec(globalPosition);
        if (!picked)
            return;
        chosen = literals[size_t(picked->data().toInt())];
    }
    const auto color = ColorDialog::getColor(chosen.color, this, tr("Edit Color"), true, documentColors());
    if (!color)
        return;
    const qint64 start = lineStart + chosen.start;
    replaceRange(start, start + chosen.length, QString::fromLatin1(formatColorLiteral(chosen, *color)));
}

bool EditorView::replaceRange(qint64 start, qint64 end, const QString &text)
{
    if (m_document->isReadOnly() || start < 0 || end < start || end > m_document->size())
        return false;
    const QByteArray bytes = m_document->encodeText(text);
    m_document->breakUndoGroup();
    m_document->replace(start, end - start, bytes);
    m_document->breakUndoGroup();
    setSelection(start + bytes.size(), start + bytes.size());
    return true;
}

void EditorView::paintErrors(QPainter &painter, const LineLayout &layout, int row, qreal originX, int y) const
{
    const bool lastRow = row + 1 == layout.rowCount();
    const qint64 rowStart = boundaryOffset(layout, layout.rowBegin(row));
    const qint64 rowEnd = lastRow ? layout.decodedEnd : boundaryOffset(layout, layout.rowEnd(row));
    const std::vector<const SyntaxError *> errors = m_structure->errorsIn(rowStart, rowEnd);
    if (errors.empty())
        return;
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setBrush(Qt::NoBrush);
    const int height = rowHeight(layout, row);
    const qreal bottom = y + height - 1.5;
    auto wave = [&](qreal x1, qreal x2) {
        QPainterPath path(QPointF(x1, bottom));
        bool up = true;
        for (qreal x = x1 + 2; x < x2 + 2; x += 2, up = !up)
            path.lineTo(std::min(x, x2), up ? bottom - 2 : bottom);
        painter.drawPath(path);
    };
    for (const SyntaxError *error : errors) {
        if (!isShown(*error))
            continue;
        const SyntaxError::Severity severity = error->severity;
        painter.setPen(QPen(severity == SyntaxError::Severity::Error     ? m_theme.error
                            : severity == SyntaxError::Severity::Warning ? m_theme.warning
                                                                         : m_theme.hint,
                            1));
        if (error->length > 0) {
            const qint64 from = std::max(error->offset, rowStart);
            const qint64 to = std::min(error->offset + error->length, rowEnd);
            if (to < from || (to == from && error->offset + error->length > rowEnd))
                continue;
            const qreal x1 = originX + xInRow(layout, row, from);
            const qreal x2 = std::max(originX + xInRow(layout, row, to), x1 + m_spaceWidth / 2);
            if (severity == SyntaxError::Severity::Hint) {
                // Dotted: less loud than an error.
                for (qreal x = x1; x < x2; x += 3)
                    painter.fillRect(QRectF(x, bottom - 1, 1.5, 1.5), m_theme.hint);
                continue;
            }
            wave(x1, x2);
        } else {
            // Something is missing here: a small wedge pointing at the gap, and a short wave.
            if (error->offset < rowStart || error->offset > rowEnd)
                continue;
            const qreal x = originX + xInRow(layout, row, error->offset);
            QPainterPath wedge;
            wedge.moveTo(x - 3, y + height);
            wedge.lineTo(x, y + height - 5);
            wedge.lineTo(x + 3, y + height);
            painter.drawPath(wedge);
            wave(x - 1, x + std::max<qreal>(m_spaceWidth, 6));
        }
    }
    painter.restore();
}

void EditorView::refreshGutterToolTip()
{
    if (m_gutterTipLine < 0 || !m_gutterToolTip || !QToolTip::isVisible())
        return;
    const QString text = m_gutterToolTip(m_gutterTipLine);
    if (!text.isEmpty())
        QToolTip::showText(m_gutterTipPos, text, viewport());
}

bool EditorView::viewportEvent(QEvent *event)
{
    if (event->type() == QEvent::ToolTip) {
        const auto *help = static_cast<QHelpEvent *>(event);
        // Over the line numbers and the change bar: what the provider knows about the line.
        m_gutterTipLine = -1;
        if (m_gutterToolTip && help->pos().x() >= kBookmarkWidth && help->pos().x() < m_gutterWidth) {
            const qint64 line = lineAtPoint(help->pos());
            const QString text = line >= 0 ? m_gutterToolTip(line) : QString();
            if (!text.isEmpty()) {
                m_gutterTipLine = line;
                m_gutterTipPos = help->globalPos();
                QToolTip::showText(help->globalPos(), text, viewport());
                return true;
            }
        }
        const qint64 offset = offsetAtPoint(help->pos());
        QStringList messages;
        for (const SyntaxError *error : m_structure->errorsIn(offset - 1, offset + 1)) {
            if (isShown(*error) && offset >= error->offset - 1 && offset <= error->offset + std::max<qint64>(error->length, 1))
                messages << error->message;
        }
        if (const auto link = linkAtOffset(offset); link && messages.isEmpty()) {
            if (m_reading)
                messages << link->target << tr("Click to open");
            else if (link->target.startsWith(QLatin1String("wplus-address:"))) // decompiled code
                messages << tr("Address 0x%1").arg(link->target.mid(14)) << tr("Ctrl+Click shows it in the open program");
            else if (const QUrl web = webLinkFor(link->target); web.isValid())
                messages << web.toString() << tr("Ctrl+Click shows its source in w+");
            else if (const QUrl url(link->target); isWebLink(url) && url.scheme().startsWith(QLatin1String("http")))
                messages << link->target << tr("Ctrl+Click opens it in the browser, Ctrl+Shift+Click shows its source in w+");
            else if (isWebLink(url))
                messages << link->target << tr("Ctrl+Shift+Click opens the file in w+ (saving uploads it)");
            else
                messages << link->target << tr("Ctrl+Click to open");
        }
        if (const auto hit = objectAtPoint(help->pos()); hit && messages.isEmpty()
                                                         && hit->second.object.kind == InlineObject::Kind::Image) {
            const LayoutObject &image = hit->second;
            messages << image.object.source;
            if (image.path.isEmpty() && !networkHost(resolvePath(image.object.source)).isEmpty())
                messages << tr("Images on other computers are not loaded");
            else if (image.path.isEmpty())
                messages << tr("Images from the web are not loaded");
            else if (ImageCache::instance().lookup(image.path).state == ImageCache::State::Failed)
                messages << tr("The image could not be loaded");
        }
        // What the format knows about the word (e.g. how a command is used).
        bool rich = false;
        clearHoverMark();
        if (FormatPlugin *format = formatAt(offset + 1); format && offset >= 0) {
            const LineLayout layout = layoutAt(offset);
            const QByteArray line = m_document->read(layout.start, std::min<qint64>(layout.contentEnd - layout.start, 8192));
            const std::shared_ptr<const StructureTree> tree = m_structure->tree();
            HoverRequest request;
            request.tree = tree.get();
            request.offset = offset;
            request.lineStart = layout.start;
            request.line = line;
            request.documentSize = m_document->size();
            request.read = [this](qint64 from, qint64 length) { return m_document->read(from, length); };
            request.filePath = m_document->filePath();
            if (const std::optional<HoverInfo> info = format->hoverInfo(request); info && !info->text.isEmpty()) {
                if (!messages.isEmpty())
                    messages << QString();
                messages << info->text;
                rich = true;
                m_hoverLineStart = layout.start;
                if (info->markStart >= 0 && info->markEnd >= info->markStart) {
                    m_hoverMarkStart = info->markStart;
                    m_hoverMarkEnd = info->markEnd;
                    viewport()->update();
                }
            }
        }
        // What the XML Schema says about the element or attribute name under the mouse.
        if (const auto xmlSchema = m_structure->xmlSchema(); xmlSchema && offset >= 0 && m_document->size() <= kMaxSchemaHintBytes) {
            const std::shared_ptr<const StructureTree> tree = m_structure->tree();
            const int node = m_structure->nodeAt(offset);
            if (tree && node >= 0) {
                const StructureNode &s = tree->nodes[size_t(node)];
                if (s.nameStart >= 0 && offset >= s.nameStart && offset <= s.nameStart + s.nameLength) {
                    const Encoding encoding = m_document->textEncoding();
                    const QString text = XmlSchema::describe(*xmlSchema, *tree, m_document->read(0, m_document->size()), node,
                                                             [encoding](QByteArrayView b) { return decodeToString(b.toByteArray(), encoding); });
                    if (!text.isEmpty()) {
                        if (!messages.isEmpty())
                            messages << QString();
                        messages << text;
                        rich = true;
                    }
                }
            }
        }
        // What the JSON Schema says about the key under the mouse.
        if (const auto schema = m_structure->schema(); schema && offset >= 0 && m_document->size() <= kMaxSchemaHintBytes) {
            const std::shared_ptr<const StructureTree> tree = m_structure->tree();
            const int node = m_structure->nodeAt(offset);
            if (tree && node >= 0) {
                const StructureNode &s = tree->nodes[size_t(node)];
                if (s.nameStart >= 0 && offset >= s.nameStart && offset <= s.nameStart + s.nameLength) {
                    const Encoding encoding = m_document->textEncoding();
                    const QString text = JsonSchema::describe(*schema, *tree, m_document->read(0, m_document->size()), node,
                                                              [encoding](QByteArrayView b) { return decodeToString(b.toByteArray(), encoding); });
                    if (!text.isEmpty()) {
                        if (!messages.isEmpty())
                            messages << QString();
                        messages << text;
                        rich = true;
                    }
                }
            }
        }
        if (messages.isEmpty()) {
            QToolTip::hideText();
        } else if (rich) {
            // As rich text, so "<" in a syntax line is not taken for a tag; lines wrap.
            QStringList escaped;
            for (const QString &message : std::as_const(messages))
                escaped << message.toHtmlEscaped();
            QToolTip::showText(help->globalPos(),
                               QStringLiteral("<p style=\"white-space:pre-wrap\">") + escaped.join(QStringLiteral("<br>")) + QStringLiteral("</p>"),
                               viewport());
        } else {
            // Text from the document (a link, an image's source) that looks like HTML would be
            // shown as rich text, which loads <img src> by itself: then as plain text.
            const QString text = messages.join(QLatin1Char('\n'));
            QToolTip::showText(help->globalPos(), Qt::mightBeRichText(text) ? Qt::convertFromPlainText(text) : text, viewport());
        }
        return true;
    }
    return QAbstractScrollArea::viewportEvent(event);
}

void EditorView::paintGutter(QPainter &painter, const std::vector<GutterRow> &rows, qint64 caretLine) const
{
    painter.fillRect(QRect(0, 0, m_gutterWidth, viewport()->height()), m_theme.gutterBackground);
    for (const GutterRow &gutterRow : rows) {
        const qint64 line = gutterRow.line;
        const int row = gutterRow.row;
        const int y = gutterRow.y;
        const qreal textTop = y + gutterRow.baseline - m_ascent; // numbers sit on the row's baseline
        // Rows thinner than a line (a table's |---|, a code block's fences drawn as its border)
        // get no number: it would overlap the next one.
        if (m_settings.showLineNumbers && gutterRow.height >= m_lineHeight) {
            const QRectF area(kBookmarkWidth, textTop, m_numbersWidth - 6, m_lineHeight);
            if (row == 0) {
                painter.setPen(line == caretLine && !m_printing ? m_theme.currentLineNumber : m_theme.lineNumber);
                painter.drawText(area, Qt::AlignRight | Qt::AlignVCenter, QString::number(line + 1));
            } else if (m_settings.showWrapMarkers) {
                painter.setPen(m_theme.lineNumber);
                painter.drawText(area, Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("↪"));
            }
        }
        if (m_annotationX >= 0 && line >= 0 && line < qint64(m_annotations.size())) {
            const LineAnnotation &annotation = m_annotations[size_t(line)];
            const QRect cell(m_annotationX, y, m_annotationWidth, gutterRow.height);
            const bool hovered = !annotation.key.isEmpty() && annotation.key == m_annotationHover;
            if (hovered || annotation.age > 0) {
                QColor tint = m_theme.annotationRecent;
                tint.setAlphaF(hovered ? 0.55f : 0.08f + 0.37f * std::clamp(annotation.age, 0.f, 1.f));
                painter.fillRect(cell, tint);
            }
            if (row == 0 && !annotation.text.isEmpty()) {
                painter.setPen(hovered ? m_theme.currentLineNumber : m_theme.lineNumber);
                const QRectF area(m_annotationX + 6, textTop, m_annotationWidth - 10, m_lineHeight);
                painter.drawText(area, Qt::AlignLeft | Qt::AlignVCenter,
                                 painter.fontMetrics().elidedText(annotation.text, Qt::ElideRight, int(area.width())));
            }
        }
        const bool lineFold = row == 0 && line >= 0 && m_structure->foldRegionAt(line);
        if (!m_printing && m_foldMarginX >= 0 && (lineFold || gutterRow.fold != 0)) { // no fold boxes on paper
            // A box with "-" (open) or "+" (folded).
            const qreal size = std::min<qreal>(9, m_lineHeight - 4);
            const QRectF box(m_foldMarginX + (kFoldMarginWidth - size) / 2, textTop + (m_lineHeight - size) / 2, size, size);
            painter.setPen(QPen(m_theme.foldMarker, 1));
            painter.setBrush(m_theme.gutterBackground);
            painter.drawRect(box);
            const QPointF c = box.center();
            painter.drawLine(QPointF(box.left() + 2, c.y()), QPointF(box.right() - 2, c.y()));
            if (lineFold ? isFolded(line) : gutterRow.fold == 2)
                painter.drawLine(QPointF(c.x(), box.top() + 2), QPointF(c.x(), box.bottom() - 2));
        }
        if (gutterRow.note) // a blue stripe at the left edge, also while the notes column is hidden
            painter.fillRect(QRect(0, y, 3, gutterRow.height), m_theme.note);
        if (gutterRow.bookmark) {
            // A ribbon with a notch at the bottom.
            const qreal w = 8;
            const qreal h = std::min<qreal>(12, m_lineHeight - 2);
            const qreal left = (kBookmarkWidth - w) / 2 + 1;
            const qreal top = textTop + (m_lineHeight - h) / 2;
            QPainterPath ribbon;
            ribbon.moveTo(left, top);
            ribbon.lineTo(left + w, top);
            ribbon.lineTo(left + w, top + h);
            ribbon.lineTo(left + w / 2, top + h - 3);
            ribbon.lineTo(left, top + h);
            ribbon.closeSubpath();
            painter.save();
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(m_theme.bookmark);
            painter.drawPath(ribbon);
            painter.restore();
        }
        if (!gutterRow.colors.empty()) { // CSS: the line's colors as stripes of one swatch
            const qreal size = std::min<qreal>(10, m_lineHeight - 4);
            const QRectF swatch(kBookmarkWidth + m_numbersWidth + (kColorColumnWidth - size) / 2 - 1,
                                textTop + (m_lineHeight - size) / 2, size, size);
            const qreal stripe = size / qreal(gutterRow.colors.size());
            for (size_t i = 0; i < gutterRow.colors.size(); ++i)
                painter.fillRect(QRectF(swatch.left() + stripe * qreal(i), swatch.top(), stripe, size), gutterRow.colors[i]);
            QColor border = m_theme.text;
            border.setAlpha(110);
            painter.setPen(QPen(border, 1));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(swatch.adjusted(0.5, 0.5, -0.5, -0.5));
        }
        const QRect bar(kBookmarkWidth + m_numbersWidth + m_colorColumnWidth + 2, y + gutterRow.gapTop, kChangeBarWidth,
                        gutterRow.height - gutterRow.gapTop - gutterRow.gapBottom);
        if (gutterRow.gapTop > 0)
            paintFiller(painter, QRect(0, y, m_gutterWidth, gutterRow.gapTop));
        if (gutterRow.gapBottom > 0)
            paintFiller(painter, QRect(0, y + gutterRow.height - gutterRow.gapBottom, m_gutterWidth, gutterRow.gapBottom));
        if (gutterRow.error) { // syntax errors are always marked
            painter.fillRect(bar, m_theme.error);
            continue;
        }
        if (m_diff) { // compare mode: the bar shows the differences
            if (gutterRow.diff != 0)
                painter.fillRect(bar, m_theme.diffBar(gutterRow.diff == 1, m_diff->isLeft()));
            continue;
        }
        if (!m_settings.showChangeBar)
            continue;
        bool deletedAbove = false;
        if (const QColor color = changeBarColor(line, &deletedAbove); color.isValid())
            painter.fillRect(bar, color);
        if (deletedAbove && gutterRow.row == 0) { // a small wedge where lines were removed
            const int top = y + gutterRow.gapTop;
            const QPointF wedge[] = {{qreal(bar.left()), top - 4.0}, {qreal(bar.right() + 4), qreal(top)}, {qreal(bar.left()), top + 4.0}};
            painter.save();
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(m_theme.versionDeleted);
            painter.drawPolygon(wedge, 3);
            painter.restore();
        }
    }
}

void EditorView::setLineAnnotations(std::vector<LineAnnotation> annotations)
{
    if (annotations == m_annotations)
        return;
    m_annotations = std::move(annotations);
    if (m_annotations.empty())
        m_annotationHover.clear();
    updateGutterWidth();
    viewport()->update();
}

void EditorView::setVersionChanges(std::vector<VersionChange> changes)
{
    if (changes == m_versionChanges)
        return;
    m_versionChanges = std::move(changes);
    viewport()->update();
    m_minimap->invalidate();
}

QColor EditorView::changeBarColor(qint64 line, bool *deletedAbove) const
{
    if (deletedAbove)
        *deletedAbove = false;
    const ChangeTracker::State state = m_document->lineState(line);
    if (m_versionChanges.empty())
        return state == ChangeTracker::State::Modified ? m_theme.modifiedLine
               : state == ChangeTracker::State::Saved  ? m_theme.savedLine
                                                       : QColor();
    // The first change that ends at or after this line.
    auto it = std::lower_bound(m_versionChanges.begin(), m_versionChanges.end(), line,
                               [](const VersionChange &c, qint64 l) { return c.line + std::max<qint64>(c.count, 1) <= l; });
    QColor color;
    for (; it != m_versionChanges.end() && it->line <= line; ++it) {
        if (it->kind == VersionChange::Kind::Deleted) {
            if (it->line == line && deletedAbove)
                *deletedAbove = true;
        } else if (line < it->line + it->count) {
            color = it->kind == VersionChange::Kind::Added ? m_theme.versionAdded : m_theme.versionModified;
        }
    }
    // Not saved yet: always that color (the wedge for deleted lines stays).
    return state == ChangeTracker::State::Modified ? m_theme.modifiedLine : color;
}

void EditorView::setDiff(std::shared_ptr<DiffDecorations> diff)
{
    m_diff = std::move(diff);
    invalidateLayouts(); // filler rows change the line heights
    updateScrollBars();
    viewport()->update();
    m_minimap->invalidate();
}

void EditorView::paintFiller(QPainter &painter, const QRect &rect) const
{
    painter.fillRect(rect, m_theme.diffFiller);
    painter.fillRect(rect, QBrush(m_theme.diffFillerHatch, Qt::BDiagPattern));
}

void EditorView::paintDiff(QPainter &painter, const LineLayout &layout, qint64 line, int row, qreal originX, int y) const
{
    if (line < 0)
        return;
    const auto state = m_diff->stateOf(line);
    const int top = y + (row == 0 ? layout.gapTop : 0);
    const int height = rowHeight(layout, row) - (row == 0 ? layout.gapTop : 0)
                       - (row + 1 == layout.rowCount() ? layout.gapBottom : 0);
    const QRectF full(m_gutterWidth, top, viewport()->width() - m_gutterWidth, height);
    if (state != DiffDecorations::LineState::Equal) {
        painter.fillRect(full, state == DiffDecorations::LineState::Changed ? m_theme.diffChanged
                               : m_diff->isLeft()                         ? m_theme.diffDeleted
                                                                          : m_theme.diffInserted);
    }
    if (state == DiffDecorations::LineState::Changed) {
        const qint64 rowStart = boundaryOffset(layout, layout.rowBegin(row));
        const qint64 rowEnd = row + 1 == layout.rowCount() ? layout.decodedEnd : boundaryOffset(layout, layout.rowEnd(row));
        for (const auto &[from, to] : m_diff->changedWords(line, layout.bytes)) {
            const qint64 a = std::max(layout.start + from, rowStart);
            const qint64 b = std::min(layout.start + to, rowEnd);
            if (b <= a)
                continue;
            const qreal x1 = xInRow(layout, row, a);
            const qreal x2 = xInRow(layout, row, b);
            painter.fillRect(QRectF(originX + x1, top, x2 - x1, height), m_theme.diffChangedWord);
        }
    }
    // A frame around the current difference: lines above and below it.
    const int current = m_diff->currentBlock();
    if (current >= 0 && current < int(m_diff->result().blocks.size())) {
        const DiffBlock &block = m_diff->result().blocks[size_t(current)];
        const qint64 first = m_diff->isLeft() ? block.leftLine : block.rightLine;
        const qint64 count = m_diff->isLeft() ? block.leftCount : block.rightCount;
        painter.save();
        painter.setPen(QPen(m_theme.diffCurrent, 1.5));
        if (count == 0 && line == first && row == 0) // the block is only on the other side: a line where it would be
            painter.drawLine(QPointF(m_gutterWidth, top + 0.5), QPointF(viewport()->width(), top + 0.5));
        if (line == first && row == 0 && count > 0)
            painter.drawLine(QPointF(m_gutterWidth, top + 0.5), QPointF(viewport()->width(), top + 0.5));
        if (line == first + count - 1 && row + 1 == layout.rowCount() && count > 0)
            painter.drawLine(QPointF(m_gutterWidth, top + height - 1), QPointF(viewport()->width(), top + height - 1));
        painter.restore();
    }
}

void EditorView::paintEvent(QPaintEvent *)
{
    QPainter painter(viewport());
    const QRect area = viewport()->rect();
    painter.fillRect(area, m_theme.background);
    painter.setFont(font());

    const qint64 firstLine = firstVisibleLine(); // -1: not indexed yet, lines get no numbers
    const int maxRows = area.height() / m_lineHeight + 1;
    std::vector<qint64> starts = firstLine >= 0 ? m_document->lineStarts(firstLine, maxRows + 1) : std::vector<qint64>();
    const Occurrence occurrence = currentOccurrence();
    const qreal originX = textOriginX();
    if (m_binary && m_settings.binarySections) // a large binary file: the parts of the shown piece
        m_binary->show(m_topStart, std::min(m_document->size(), m_topStart + 4096));

    // Lay out the visible lines and list the visible rows. Lines the index does not
    // know yet are found by layoutRange(); folded lines are skipped.
    std::vector<LineLayout> layouts;
    std::vector<qint64> layoutLines;       // line number of each layout (-1: not known yet)
    std::vector<std::pair<int, int>> rows; // (index into layouts, row)
    std::vector<int> rowY;                 // top of each row (rows differ in height with headings and images)
    int bottom = -m_topPixel; // scrolled into a tall top row (compare mode: its filler rows)
    qint64 line = firstLine;
    size_t startIndex = 0; // index into `starts` of `line`
    qint64 position = m_topStart;
    for (int i = 0; int(rows.size()) < maxRows && bottom < area.height(); ++i) {
        const bool known = startIndex + 1 < starts.size();
        layouts.push_back(layoutRange(position, known ? starts[startIndex + 1] : m_document->size(), known));
        layoutLines.push_back(line);
        const LineLayout &layout = layouts.back();
        const int firstRow = i == 0 ? std::min(m_topRow, layout.rowCount() - 1) : 0;
        for (int row = firstRow; row < layout.rowCount() && int(rows.size()) < maxRows && bottom < area.height(); ++row) {
            rows.emplace_back(i, row);
            rowY.push_back(bottom);
            bottom += rowHeight(layout, row);
        }
        if (!layout.hasEnding)
            break; // the last line
        const qint64 next = line >= 0 ? m_folds.nextVisible(line) : -1;
        if (line < 0 || next == line + 1) {
            position = layout.next;
            ++startIndex;
            line = line >= 0 ? line + 1 : -1;
        } else { // jump over a folded block
            starts = m_document->lineStarts(next, maxRows + 1);
            if (starts.empty() || next >= m_document->lineCount())
                break;
            startIndex = 0;
            position = starts[0];
            line = next;
        }
    }
    const auto holdsCaret = [this](const LineLayout &layout) { return contains(layout, m_caret); };
    const qint64 caretLine = firstLine >= 0 ? this->caretLine() : -1;

    painter.save();
    painter.setClipRect(QRect(m_gutterWidth, 0, area.width() - m_gutterWidth, area.height()));

    // The object/array (or Markdown section) around the caret. While the tree is outdated by
    // typing, the last one moved with the edits, as long as the caret is still in it: dropping
    // it made the tint and the boxes on it flicker on every key (bug 2026-11-25).
    qint64 blockStart = -1;
    qint64 blockEnd = -1;
    bool blockClosed = false;
    if (m_settings.highlightBlock && m_structure->tree()) {
        if (!m_structure->isPending()) {
            m_heldContainer = {};
            if (const int node = m_structure->containerAt(m_caret); node >= 0) {
                const StructureNode &container = m_structure->tree()->nodes[size_t(node)];
                m_heldContainer = {container.start, container.end, container.closed};
            }
        }
        if (m_heldContainer.start >= 0 && m_caret >= m_heldContainer.start && m_caret <= m_heldContainer.end) {
            blockStart = m_heldContainer.start;
            blockEnd = m_heldContainer.end;
            blockClosed = m_heldContainer.closed;
        }
    }

    // Pass 1: backgrounds (block, current line, occurrences, selection).
    qreal widest = 0;
    std::vector<QRectF> pointerRows; // the pointer's part of each row on screen
    for (size_t k = 0; k < rows.size(); ++k) {
        const auto [index, row] = rows[k];
        const LineLayout &layout = layouts[size_t(index)];
        const int y = rowY[k];
        widest = std::max(widest, layout.rowWidth(row));
        // The tint around the caret first: code and quote boxes and tables keep their colors on it.
        if (blockStart >= 0)
            paintBlock(painter, layout, row, originX, y, blockStart, blockEnd, false, blockClosed);
        paintBlockDecoration(painter, layout, row, originX, y, area.width()); // code and quote boxes, tables
        if (layout.tint) {
            if (const QColor tint = m_theme.lineTint(TokenKind(layout.tint - 1)); tint.isValid())
                painter.fillRect(QRectF(m_gutterWidth, y, area.width(), rowHeight(layout, row)), tint);
        }
        if (m_settings.highlightCurrentLine && holdsCaret(layout) && !hasSelection())
            painter.fillRect(QRectF(m_gutterWidth, y, area.width(), rowHeight(layout, row)), m_theme.currentLine);
        if (m_hoverMarkStart >= 0 && layout.start <= m_hoverMarkEnd && layout.contentEnd >= m_hoverMarkStart)
            painter.fillRect(QRectF(m_gutterWidth, y, area.width(), rowHeight(layout, row)), m_theme.hoverMark);
        if (blockStart >= 0)
            paintBlock(painter, layout, row, originX, y, blockStart, blockEnd, true, blockClosed);
        if (m_diff)
            paintDiff(painter, layout, layoutLines[size_t(index)], row, originX, y);
        paintRowBackground(painter, layout, row, originX, y, occurrence);
        if (m_pointer) { // the command line's pointer: framed, collected for the note
            const bool last = row + 1 == layout.rowCount();
            const qint64 rowStart = boundaryOffset(layout, layout.rowBegin(row));
            const qint64 rowEnd = last ? layout.decodedEnd : boundaryOffset(layout, layout.rowEnd(row));
            const qint64 from = std::max(m_pointer->start, rowStart);
            const qint64 to = std::min(m_pointer->end, rowEnd);
            if (from < to || (from == to && m_pointer->start == m_pointer->end && from >= rowStart && from <= rowEnd)) {
                const qreal x1 = xInRow(layout, row, from);
                const qreal x2 = std::max(x1 + 3, xInRow(layout, row, to));
                const QRectF box(originX + x1, y, x2 - x1, rowHeight(layout, row));
                pointerRows.push_back(box);
            }
        }
        // Filler rows cover whatever was drawn into them.
        if (row == 0 && layout.gapTop > 0)
            paintFiller(painter, QRect(m_gutterWidth, y, area.width() - m_gutterWidth, layout.gapTop));
        if (row + 1 == layout.rowCount() && layout.gapBottom > 0)
            paintFiller(painter, QRect(m_gutterWidth, y + rowHeight(layout, row) - layout.gapBottom, area.width() - m_gutterWidth,
                                       layout.gapBottom));
    }

    // The page guide goes over the backgrounds, so the current line does not hide it.
    // A cosmetic pen on a whole pixel keeps it a crisp single device pixel.
    if (m_settings.showPageGuide) {
        const int guideX = qRound(originX + m_settings.pageWidthColumns * m_spaceWidth);
        painter.setPen(QPen(m_theme.pageGuide, 0));
        painter.drawLine(guideX, 0, guideX, area.height());
    }

    // Pass 2: text and caret.
    const bool caretShown = m_caretVisible && hasFocus() && !m_reading;
    for (size_t k = 0; k < rows.size(); ++k) {
        const auto [index, row] = rows[k];
        const LineLayout &layout = layouts[size_t(index)];
        const int y = rowY[k];
        const qreal textTop = y + rowBaseline(layout, row) - m_ascent;
        paintRowText(painter, layout, row, originX, y);
        if (!m_reading) { // reading: no marks of mistakes
            paintErrors(painter, layout, row, originX, y);
            paintSpelling(painter, layout, row, originX, y);
        }
        if (row + 1 == layout.rowCount() && isFolded(layoutLines[size_t(index)])) {
            // "⋯ }," after a folded line: what the closing line holds.
            const QString text = foldPlaceholder(layoutLines[size_t(index)]);
            const QFontMetricsF metrics(font());
            const QRectF box(originX + placeholderX(layout), textTop + 2, metrics.horizontalAdvance(text) + 8, m_lineHeight - 4);
            painter.setPen(Qt::NoPen);
            painter.setBrush(m_theme.foldPlaceholder);
            painter.drawRoundedRect(box, 3, 3);
            painter.setPen(m_theme.foldPlaceholderText);
            painter.drawText(box, Qt::AlignCenter, text);
        }
        if (caretShown) { // the extra cursors
            for (const MultiCursor &cursor : m_extraCursors) {
                if (!contains(layout, cursor.caret))
                    continue;
                const auto [cursorRow, cursorX] = rowAndX(layout, cursor.caret);
                if (cursorRow == row)
                    painter.fillRect(QRectF(originX + cursorX, y + rowBaseline(layout, row) - m_ascent,
                                            m_document->isReadOnly() ? 1 : std::clamp(m_settings.caretWidth, 1, 4), m_lineHeight),
                                     m_theme.caret);
            }
        }
        if (caretShown && holdsCaret(layout)) {
            auto [caretRow, x] = rowAndX(layout, m_caret);
            if (layout.ghostRow >= 0 && m_caret == m_ghostOffset) { // the caret stays before the preview
                caretRow = layout.ghostRow;
                x = layout.ghostX;
            }
            if (caretRow == row) {
                // As tall as the text at the caret (headings are larger).
                const int count = int(layout.units.size());
                const int unit = std::min(unitIndexAt(layout, m_caret), count) - (unitIndexAt(layout, m_caret) >= count ? 1 : 0);
                const qreal scale = unit >= 0 && !layout.sizes.empty() ? headingScale(layout.sizes[size_t(unit)]) : 1.0;
                const qreal top = y + rowBaseline(layout, row) - m_ascent * scale;
                qreal width = m_document->isReadOnly() ? 1 : std::clamp(m_settings.caretWidth, 1, 4);
                QColor color = m_theme.caret;
                if (m_overwrite && !m_document->isReadOnly() && !hasSelection()) {
                    // Overwrite mode: a see-through block over the character that is replaced.
                    const qint64 end = overwrittenEnd(m_caret);
                    const auto [endRow, endX] = rowAndX(layout, end);
                    width = end > m_caret && endRow == row && endX > x ? endX - x : QFontMetricsF(font()).averageCharWidth();
                    color.setAlpha(110);
                }
                painter.fillRect(QRectF(originX + x, top, width, m_lineHeight * scale), color);
            }
        }
    }
    if (m_dropCaret >= 0) { // where dragged text would go
        for (size_t k = 0; k < rows.size(); ++k) {
            const auto [index, row] = rows[k];
            const LineLayout &layout = layouts[size_t(index)];
            if (!contains(layout, m_dropCaret))
                continue;
            const auto [dropRow, dropX] = rowAndX(layout, m_dropCaret);
            if (dropRow == row)
                painter.fillRect(QRectF(originX + dropX, rowY[k] + rowBaseline(layout, row) - m_ascent, 2, m_lineHeight), m_theme.caret);
        }
    }
    paintPointer(painter, pointerRows);
    painter.restore();

    std::vector<GutterRow> gutterRows;
    gutterRows.reserve(rows.size());
    std::vector<NotesColumn::Line> noteLines;
    const bool anyNotes = !m_document->marks()->notes().empty();
    int noteLayout = -1;
    bool noteLine = false;
    for (size_t k = 0; k < rows.size(); ++k) {
        const auto [index, row] = rows[k];
        const LineLayout &layout = layouts[size_t(index)];
        GutterRow gutterRow;
        gutterRow.line = layoutLines[size_t(index)];
        gutterRow.row = row;
        gutterRow.y = rowY[k];
        gutterRow.height = rowHeight(layout, row);
        gutterRow.baseline = rowBaseline(layout, row);
        if (row == 0) {
            // Only errors are marked in the change bar, not warnings or hints.
            for (const SyntaxError *error : m_structure->errorsIn(layout.start, layout.contentEnd))
                gutterRow.error = gutterRow.error || error->severity == SyntaxError::Severity::Error;
        }
        gutterRow.bookmark = row == 0 && m_document->marks()->hasBookmark(layout.start);
        if (anyNotes && int(index) != noteLayout) {
            noteLayout = int(index);
            noteLine = !m_document->marks()->notesIn(layout.start, std::max(layout.next, layout.start + 1)).empty();
        }
        gutterRow.note = anyNotes && noteLine;
        if (row == 0 || noteLines.empty() || noteLines.back().start != layout.start)
            noteLines.push_back({layout.start, std::max(layout.next, layout.start), rowY[k], gutterRow.height});
        if (row == 0 && m_colorColumnWidth > 0)
            for (size_t c = 0; c < std::min<size_t>(4, layout.colorLiterals.size()); ++c)
                gutterRow.colors.push_back(layout.colorLiterals[c].color);
        if (m_diff && gutterRow.line >= 0) {
            const auto state = m_diff->stateOf(gutterRow.line);
            gutterRow.diff = state == DiffDecorations::LineState::Changed ? 1 : state == DiffDecorations::LineState::Only ? 2 : 0;
            gutterRow.gapTop = row == 0 ? layout.gapTop : 0;
            gutterRow.gapBottom = row + 1 == layout.rowCount() ? layout.gapBottom : 0;
        }
        const qint64 open = layout.rowCount() > 1 || !layout.collapsed.empty() ? inlineFoldableAt(layout, row) : -1;
        gutterRow.fold = open < 0 ? 0 : isInlineFolded(open) ? 2 : 1;
        gutterRows.push_back(gutterRow);
    }
    if (!bareGutter())
        paintGutter(painter, gutterRows, caretLine);
    if (m_notesColumn->isVisible() && !m_printing)
        m_notesColumn->setLines(std::move(noteLines));
    if (!layouts.empty()) // CSV: the header row stays on top
        paintStickyHeader(painter, layouts.front().start, originX);

    // Logical lines on screen (more than rows when lines are folded); the minimap shows them.
    const qint64 span = firstLine < 0 || layoutLines.empty() || layoutLines.back() < 0 ? qint64(layouts.size())
                                                                                     : layoutLines.back() - firstLine + 1;
    if (span != m_visibleLines) {
        m_visibleLines = std::max<qint64>(1, span);
        QMetaObject::invokeMethod(this, &EditorView::viewportChanged, Qt::QueuedConnection);
    }
    if (m_settings.wrapMode != WrapMode::WindowWidth && widest > m_widestLine) {
        m_widestLine = widest;
        QMetaObject::invokeMethod(this, &EditorView::updateScrollBars, Qt::QueuedConnection);
    }
}

} // namespace wplus
