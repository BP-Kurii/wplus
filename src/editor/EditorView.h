#pragma once

#include "editor/wplus_editor_export.h"

#include <wplus/ColorLiteral.h>

#include "EditorSettings.h"
#include "EditorTheme.h"
#include "FoldingModel.h"
#include "SpellService.h"
#include "TextCommands.h"
#include "core/Document.h"
#include "core/Indentation.h"
#include "core/LineDecoder.h"

#include <QAbstractScrollArea>
#include <QBasicTimer>
#include <QColor>
#include <QFont>
#include <QHash>
#include <QSet>
#include <QPixmap>

#include <array>
#include <functional>
#include <memory>
#include <map>
#include <vector>

namespace wplus {

class DiffDecorations;
class DisplayFilterSet;
class CompletionPopup;
class DocumentStructure;
class OccurrenceCounter;
class InlineSuggestionProviders;
class MinimapView;
class NotesColumn;

// The text editor widget: line numbers, change bar, text area with page-width
// guide, optional word wrap and minimap. Only visible lines are laid out and
// painted, so painting cost does not depend on the size of the document.
//
// Positions (caret, selection) are byte offsets into the document. The top of
// the view is the start offset of the first visible line (m_topStart) plus the
// number of its rows scrolled out (m_topRow; with word wrap or formatting a
// line has several rows). Navigation walks lines by offset, so it also works
// in huge files whose line index is not complete yet. The vertical
// scroll bar counts visible lines, or the byte position while indexing.
class WPLUS_EDITOR_EXPORT EditorView : public QAbstractScrollArea
{
    Q_OBJECT

public:
    explicit EditorView(Document *document, QWidget *parent = nullptr);

    Document *document() const { return m_document; }
    const EditorTheme &theme() const { return m_theme; }
    void setTheme(const EditorTheme &theme);

    void setSettings(const EditorSettings &settings);
    // Filters that hide text in the display (from plugins); not owned.
    void setDisplayFilters(DisplayFilterSet *filters);
    const EditorSettings &settings() const { return m_userSettings; } // as set, not as the reading view changes them

    // The file format: highlighting, error markers and the structure
    // tree (block highlighting, status bar path). nullptr: plain text. Not owned.
    void setFormat(FormatPlugin *format);
    // Formats by language name, for fenced code blocks ("json", "bash" ...).
    void setLanguageFormats(std::function<FormatPlugin *(const QString &language)> resolve);
    FormatPlugin *format() const;
    // The format at `offset`: an embedded language's there (the character before the
    // offset decides, so typing at the end of a part stays in it), else the document's.
    FormatPlugin *formatAt(qint64 offset) const;
    DocumentStructure *structure() const { return m_structure; }
    // The occurrences of the selected text in the whole document: counted on a
    // worker thread, shown in the status bar and the minimap.
    OccurrenceCounter *occurrences() const { return m_occurrences; }

    // One side of a comparison: line colors, changed words, filler rows that
    // align it with the other side. nullptr: no comparison.
    void setDiff(std::shared_ptr<DiffDecorations> diff);
    // The change bar against a version, e.g. the last Git commit: sorted, not
    // overlapping. Edits move them until the next call; lines changed since the last save
    // stay marked as unsaved.
    struct VersionChange
    {
        enum class Kind : quint8 { Added, Modified, Deleted };
        Kind kind = Kind::Modified;
        qint64 line = 0;  // Deleted: the lines were removed before this line
        qint64 count = 0; // lines (Deleted: 0)
        bool operator==(const VersionChange &) const = default;
    };
    void setVersionChanges(std::vector<VersionChange> changes);
    const std::vector<VersionChange> &versionChanges() const { return m_versionChanges; }
    // The change bar's color for a line (none: invalid), and whether lines were deleted above it.
    QColor changeBarColor(qint64 line, bool *deletedAbove = nullptr) const;
    // A tooltip for the line numbers and the change bar (e.g. Git blame): rich text
    // for a 0-based line, empty for none. The provider may answer later: then it calls
    // refreshGutterToolTip() and the tooltip shows the new text if the mouse is still there.
    using GutterToolTip = std::function<QString(qint64 line)>;
    void setGutterToolTip(GutterToolTip provider) { m_gutterToolTip = std::move(provider); }
    void refreshGutterToolTip();
    QString gutterToolTipAt(qint64 line) const { return m_gutterToolTip ? m_gutterToolTip(line) : QString(); }
    // An annotation column between the gutter and the text (e.g. Git blame): one entry
    // per line of the current text; none: no column. Lines with the same key belong together
    // (a commit): hovering one highlights the others. `age` 0..1 (1: the newest) tints the
    // background. Inserted lines get empty entries until the next call; a click emits
    // annotationClicked.
    struct LineAnnotation
    {
        QString text;
        QString key;
        float age = 0;
        bool operator==(const LineAnnotation &) const = default;
    };
    void setLineAnnotations(std::vector<LineAnnotation> annotations);
    const std::vector<LineAnnotation> &lineAnnotations() const { return m_annotations; }
    QRect annotationArea() const; // in viewport coordinates, empty without annotations

    // A place a program shows the user (the command line's "point"): the range framed in
    // the text, the note in a bubble beside it. It moves with edits elsewhere and goes when the
    // text inside it is edited, with Escape, or with setPointer({}). Scrolled into view.
    struct Pointer
    {
        qint64 start = 0;
        qint64 end = 0;
        QString note;
    };
    void setPointer(std::optional<Pointer> pointer);
    const std::optional<Pointer> &pointer() const { return m_pointer; }
    QRect pointerNoteRect() const { return m_pointerNote; } // where the bubble was drawn (empty: none)
    DiffDecorations *diff() const { return m_diff.get(); }

    // The sections of a known binary format, colored like in the hex view; not owned.
    void setBinaryAnalysis(class BinaryAnalysis *analysis);

    // Folding, based on the fold regions of the structure tree.
    const FoldingModel &folding() const { return m_folds; }
    bool isFolded(qint64 line) const { return m_folds.isFolded(line); }
    bool toggleFold(qint64 line); // the region whose header is `line`
    bool foldAt(qint64 line);     // the innermost region containing `line`
    bool unfoldAt(qint64 line);   // the folded region whose header is `line`
    void foldAll();
    void unfoldAll();
    // Autocompletion: opens the suggestions at the caret (Ctrl+Space). They
    // also open by themselves while typing when Auto-Sign is on.
    void showCompletions();

    // The grey inline preview: Tab inserts it, typing something else drops it.
    QString inlineSuggestion() const { return m_ghostText; }
    bool acceptInlineSuggestion();
    // Ctrl+Right: only the next word of the grey suggestion; the rest stays shown.
    bool acceptInlineSuggestionWord();
    void setInlineSuggestionProviders(InlineSuggestionProviders *providers) { m_inlineProviders = providers; }
    CompletionPopup *completionPopup() const { return m_completion; }
    bool isCompletionVisible() const;

    // Formatting commands of the format: the ones the selection has, and applying
    // one (one undo step; false if it does not apply or the document is read-only).
    QStringList activeFormatCommands() const;
    bool applyFormatCommand(const QString &id);
    // What applyFormatCommand(id) would put in place of the touched lines, without changing
    // anything (a form's preview); nullopt: the command does not apply.
    std::optional<QString> previewFormatCommand(const QString &id) const;
    // A command on the whole lines the selection touches (max. one layout's bytes): `edit`
    // gets them and returns the new text and selection (one undo step). False: read-only,
    // too large, or `edit` had nothing to do.
    bool editLines(const std::function<std::optional<FormatEdit>(const FormatRequest &)> &edit);
    // Edit > Line Operations, one undo step each; false: nothing to do, read-only or
    // too large. Sort and Remove Duplicates work on the whole document when the selection does
    // not span lines, Trim Trailing Space when nothing is selected.
    bool lineOperation(LineAction action);
    bool sortSelectedLines(bool descending); // natural order of the UI language ("2" < "10")
    // Tab / Shift+Tab on lines: one level of indentation more or less on every line the
    // selection touches (the caret's line without one); one undo step.
    bool indentLines(bool outdent);
    // The lines the selection touches (or the caret's line) with their line breaks; the caret
    // goes to the start of the line that follows.
    bool deleteLines();
    // The bracket that matches the one at the caret (after or before it): the caret goes before
    // it, or with `select` the brackets and all between are selected. False: no bracket or no match.
    bool goToMatchingBracket(bool select);
    // Moves (or copies) the selected bytes to `offset`, as a drag inside the editor does; one
    // undo step, the moved text selected. False inside the selection or read-only.
    bool moveSelectionTo(qint64 offset, bool copy);
    // Edit > Blank Operations with the view's tab width; the whole document when
    // nothing is selected.
    bool convertTabs(TabConversion conversion, int width = 0); // width 0: tabWidth()

    // The document's indentation: fixed (by .editorconfig or the user), else detected
    // from the text (once, again after a reload), else the format's or the settings'. A fixed
    // one also decides what the Tab key inserts. `size` is never 0 here.
    enum class IndentationSource : quint8 { Fixed, Detected, Default };
    Indentation indentation(IndentationSource *source = nullptr) const;
    void setFixedIndentation(std::optional<Indentation> indentation); // nullopt: detect again
    bool hasFixedIndentation() const { return m_fixedIndentation.has_value(); }
    // The width of a tab: the document's (.editorconfig, the user) or the settings'.
    int tabWidth() const { return std::max(1, m_tabWidth > 0 ? m_tabWidth : m_settings.tabWidth); }
    // Spelling mistakes and grammar issues of the whole document, for the panel: the
    // same words and rules as the marks in the text, found line by line without laying lines
    // out, in the first `maxBytes`. `pending` is set while words are still being checked (the
    // spell service's checked() signal follows).
    struct SpellingIssue
    {
        qint64 offset = 0;
        qint64 length = 0;
        QString text;    // the word, or the text the grammar rule looks at
        bool grammar = false;
        QString message; // grammar: what is wrong; spelling: empty
    };
    std::vector<SpellingIssue> spellingIssues(qint64 maxBytes, bool *pending = nullptr) const;
    SpellService *spellService() const { return m_spell; }

    // Large-file mode: the document is larger than the settings' limit.
    bool isLargeFile() const
    {
        return m_settings.largeFile.limitBytes > 0 && m_document->size() > m_settings.largeFile.limitBytes;
    }
    void setTabWidth(int width); // 0: the settings'

    // Edit commands of the menu and the context menu.
    const CommentSyntax *commentSyntax() const; // the format's comment markers, nullptr: none
    bool comment(CommentAction action);
    enum class TextCase : quint8 { Upper, Lower, Title, Invert };
    bool convertCase(TextCase to); // the selection; false if it has bytes that would change
    bool deleteSelection();
    // Notepad++'s "Begin/End Select": the first call remembers the caret, the second selects
    // from there to the caret; with `column` as a column selection ("Begin/End Select in
    // Column Mode").
    void beginEndSelect(bool column = false);
    bool isMarkingSelection() const { return m_selectMark >= 0; }
    bool isMarkingColumn() const { return m_selectMark >= 0 && m_selectMarkColumn; }

    // Multiple cursors and column selection. The caret and anchor are the primary
    // cursor; the others are extra. Typing, deleting, moving, copying and pasting work on all
    // of them (one undo step per key); Esc or a plain click goes back to one cursor.
    struct Cursor
    {
        qint64 anchor = 0;
        qint64 caret = 0;
    };
    std::vector<Cursor> cursors() const; // all, by position (the primary one included)
    int cursorCount() const { return 1 + int(m_extraCursors.size()); }
    void addCursor(qint64 anchor, qint64 caret); // becomes the primary one
    void clearExtraCursors();
    void addCursorVertically(int direction); // Ctrl+Alt+Up/Down: a cursor in the row above/below
    bool addNextOccurrence();               // Ctrl+D: the selection's next occurrence as a cursor
    // A column (block) selection between the positions `from` and `to`: one cursor per line,
    // between their x positions (Alt+drag).
    void selectColumn(qint64 from, qint64 to);
    // Spell checking: the window's checker (nullptr: off). Misspelled words get a red
    // wavy line; misspellingAt() finds the one at an offset (for the context menu).
    void setSpellService(SpellService *service);
    struct Misspelling
    {
        qint64 start = 0;
        qint64 end = 0;
        QString word;
        QString language; // a checked selection's language (empty: the chosen languages)
    };
    // Check Spelling In: [start, end) is checked as text in one language, whatever the
    // format says (strings only, its own words); the range follows edits.
    void checkSpellingIn(qint64 start, qint64 end, const QString &language);
    // The grammar mistake at a document offset (absolute offsets in start/length).
    std::optional<GrammarIssue> grammarAt(qint64 offset) const;
    void clearSpellingRanges();
    bool hasSpellingRanges() const { return !m_spellRanges.empty(); }
    std::optional<Misspelling> misspellingAt(qint64 offset) const;
    // Replaces [start, end) with typed text (one undo step), e.g. a spelling suggestion.
    bool replaceRange(qint64 start, qint64 end, const QString &text);
    // The context menu: the window fills it; without a builder it has the basic
    // commands. `offset` is where the click was; the caret moves there unless it is in the selection.
    using ContextMenuBuilder = std::function<void(QMenu *menu, qint64 offset)>;
    void setContextMenuBuilder(ContextMenuBuilder builder) { m_contextMenuBuilder = std::move(builder); }
    void addBasicContextActions(QMenu *menu);
    void fillContextMenu(QMenu *menu, qint64 offset); // what a right click at `offset` shows

    // The link (Markdown, ...) at a document offset, as absolute offsets, or nullopt.
    struct Link
    {
        qint64 start = 0;
        qint64 end = 0;
        QString target;
        qint64 definition = -1;      // a definition in this document instead of a target
        qint64 definitionLength = 0;
    };
    std::optional<Link> linkAtOffset(qint64 offset) const;
    // http(s), ftp(s) or sftp with a host: Ctrl+Shift+Click opens it in w+.
    static bool isWebLink(const QUrl &url);
    // The address a document was downloaded from: its relative links lead there (shown in w+
    // by linkSourceRequested), not to files beside the temporary copy.
    void setLinkBase(const QUrl &base) { m_linkBase = base; }
    QUrl linkBase() const { return m_linkBase; }
    // A relative link of a document from the web, resolved against its address (else invalid).
    QUrl webLinkFor(const QString &target) const;
    // Where the word at `offset` is defined in this document (labels, macros, functions ...).
    std::optional<Link> definitionAt(qint64 offset) const;
    // Jumps to the definition of the word at `offset` (Ctrl+Click, F12); false if there is none.
    bool goToDefinition(qint64 offset);
    // Follows a link as Ctrl+Click does: "#anchor" jumps to the heading, anything
    // else is resolved (relative to the document) and given to linkActivated().
    void openLink(const QString &target);

    // The line under a point of the viewport (also for clicks in the gutter).
    qint64 lineAtPoint(const QPoint &point) const;
    // Width of the gutter and x range of the fold margin in it (for tests).
    int gutterWidth() const { return m_gutterWidth; }
    // Notes: the column right of the minimap, shown while the document has notes (and
    // the setting allows it) or one is being written.
    NotesColumn *notesColumn() const { return m_notesColumn; }
    bool notesColumnShown() const;
    // A new note on the selection (or at the caret), opened for typing; returns its id.
    QString addNote(const QString &author);
    // The part of the gutter where a click sets or removes a bookmark: bookmark column,
    // line numbers and change bar (for tests).
    QRect bookmarkClickArea() const;

    // Folding inside formatted lines: a block whose brackets are both in
    // one long line (e.g. minified JSON) is folded by the offset of its opening bracket.
    bool isInlineFolded(qint64 openOffset) const;
    bool toggleInlineFold(qint64 openOffset);
    const std::vector<std::pair<qint64, qint64>> &inlineFolds() const { return m_inlineFolds; } // (open, close)
    int foldMarginX() const { return m_foldMarginX; }

    static constexpr int kMinZoom = 40;
    static constexpr int kMaxZoom = 400;
    static constexpr int kZoomStep = 10;
    int zoomPercent() const { return m_zoomPercent; }
    void setZoomPercent(int percent); // clamped to [kMinZoom, kMaxZoom]

    qint64 caretPosition() const { return m_caret; }
    qint64 anchorPosition() const { return m_anchor; }
    qint64 caretLine() const;
    qint64 caretColumn() const; // 1-based, counted in characters
    bool hasSelection() const { return m_anchor != m_caret; }
    qint64 selectionStart() const { return std::min(m_anchor, m_caret); }
    qint64 selectionEnd() const { return std::max(m_anchor, m_caret); }
    // Selects [anchor, caret) (or the reverse) and scrolls the caret into view.
    void setSelection(qint64 anchor, qint64 caret);
    // Replaces the selection (one undo step) and selects the new bytes. False if read-only.
    bool replaceSelectionAndSelect(const QByteArray &bytes);
    // Inserts text like a paste (one undo step, line breaks in the document's style, no
    // Auto-Sign), e.g. from the clipboard history or the character table. Read-only: nothing.
    void pasteText(QString text);
    // Overwrite mode (the Insert key): a typed character replaces the one after the caret
    // (never a line break; pastes and selections behave as in insert mode).
    bool overwriteMode() const { return m_overwrite; }
    void setOverwriteMode(bool overwrite);
    // The word (or run of spaces or punctuation) at `position`, as a double click selects it.
    std::pair<qint64, qint64> wordRangeAt(qint64 position) const;
    // The selected bytes (empty if more than `maxBytes` are selected).
    QByteArray selectedBytes(qint64 maxBytes = 1024 * 1024) const;

    // Scrolling in logical lines (used by the minimap). -1 while the top line lies
    // beyond the part of a huge file that is indexed so far.
    qint64 firstVisibleLine() const;
    // Offset of the first visible line; always known.
    qint64 topOffset() const { return m_topStart; }
    qint64 visibleLineCount() const { return m_visibleLines; }
    void scrollToLine(qint64 line);
    // Compare mode: `line` at the top, scrolled down by `pixel` (into its filler rows), so
    // both sides stay level while scrolling through a block that only one side has.
    void scrollToLinePixel(qint64 line, int pixel);
    int topPixelOffset() const { return m_topPixel; }
    int lineHeight() const { return m_lineHeight; } // one row of text in pixels (zoom included)

    // Visual rows of a logical line under the current wrap settings (for tests).
    int rowCountOfLine(qint64 line) const;
    // The rows' text and indentation in pixels, "indent:text" (for tests).
    QStringList rowsOfLine(qint64 line) const;
    // Height in pixels of a visual row (headings and images make rows taller; for tests).
    int rowHeightOfLine(qint64 line, int row = 0) const;
    // Where a visual row starts (pixels from the text area's left edge; for tests).
    qreal rowIndentOfLine(qint64 line, int row) const;
    // The color kind of the character at `offset` as drawn (embedded languages included; for tests).
    TokenKind tokenKindAt(qint64 offset) const;
    // The rendered view: display formatting is on and the format draws its
    // markup (e.g. Markdown headings without #, images, checkboxes). Lines that hold the
    // caret or the selection show their markup.
    bool rendering() const { return formatting(); }
    // CSV: whether the first line is the header of the column view; nullopt: as the
    // format detected it. The window keeps it per tab.
    void setCsvHeader(std::optional<bool> header);
    std::optional<bool> csvHeader() const { return m_csvHeader; }
    bool csvHeaderShown() const; // in effect now (format, override)
    // The CSV block of the column view (nullptr: none), and the column at an offset (-1: none).
    const BlockDecoration *csvBlock() const;
    int csvColumnAt(qint64 offset) const;
    // A line as it is drawn: hidden characters as '*' (censored) or a full block (blacked out).
    // In the rendered view concealed markup is left out and objects are shown as
    // "☐"/"☑" (checkbox), "•" (bullet), "―" (rule) and "[image]".
    QString displayedLineText(qint64 line) const;
    // The style bits (StyleBold ...) the character at `offset` is drawn with (tests).
    quint8 displayedStyleAt(qint64 offset) const;

public slots:
    void undo();
    void redo();
    void cut();
    void copy();
    void paste();
    void selectAll();

public:
    // ---- printing: the view renders pages of the text as it shows it.
    struct PrintPosition
    {
        qint64 start = 0; // a line start; -1: after the end
        int row = 0;      // the first row of that line on the page
        int height = 0;   // nextPrintPage(): the height of the rows that fit
    };
    // Printing mode: no line counts as holding the caret (Markdown stays rendered on every
    // line), and the view shows the text from a position without the end-of-text clamping
    // of scrolling.
    void setPrinting(bool printing);
    // The reading view: the text rendered and formatted (wrapped, Markdown without markup,
    // tables as tables) and not editable; no caret, no markup shown at the caret, no hints,
    // marks or block highlight. A click follows a link, a click on a checkbox toggles it
    // (the only change it allows). The document is read-only while it is on.
    void setReadingView(bool on);
    bool readingView() const { return m_reading; }
    // Line numbers, change bar and fold margin in the reading view (EditorSettings::
    // readingLineNumbers); false hides them whatever the setting says (the manual).
    void setReadingGutter(bool on);

protected:
    // The reading view's keys: the arrows, Page Up/Down, Space, Home and End scroll like a
    // browser; copying and selecting all work; anything else is left to the window.
    bool readingKey(QKeyEvent *event);

public:
    // Where the character at `offset` is drawn: its x from the text's left edge (tests).
    qreal characterX(qint64 offset) const;
    void showForPrinting(const PrintPosition &top);
    // Where the next page starts after the rows that fully fit into `height` pixels from
    // `top` (at least one row); start -1 when the text up to `end` is done. With
    // `formFeedBreaks` a line holding a form feed starts a new page. `height` of the result
    // is what the rows of this page take.
    PrintPosition nextPrintPage(const PrintPosition &top, int height, qint64 end, bool formFeedBreaks) const;
    // Lays out the lines in [start, end) once, so the images they show start loading.
    void requestImages(qint64 start, qint64 end) const;

signals:
    void caretPositionChanged();
    void overwriteModeChanged();
    void indentationChanged(); // fixed, detected or tab width (the status bar shows it)
    // Ctrl+mouse wheel: +1 / -1 zoom steps. The window decides what to zoom.
    void zoomRequested(int steps);
    // Scroll position or visible range changed (the minimap follows it).
    void viewportChanged();
    void foldingChanged();
    // Ctrl+Click on a link to a web page or a file (the window opens it).
    void linkActivated(const QUrl &url);
    // Ctrl+Shift+Click on a web link (http, https): the window shows the file's source in w+.
    void linkSourceRequested(const QUrl &url);
    void annotationClicked(qint64 line); // a click on the annotation column (0-based line)

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    bool viewportEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void changeEvent(QEvent *event) override;
    void scrollContentsBy(int dx, int dy) override;
    void keyPressEvent(QKeyEvent *event) override;
    void inputMethodEvent(QInputMethodEvent *event) override;
    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void timerEvent(QTimerEvent *event) override;

private:
    // Something drawn in place of markup in the rendered view.
    struct LayoutObject
    {
        InlineObject object;
        qint64 offset = 0; // document offset of its markup
        int first = 0; // units [first, last) it covers
        int last = 0;
        QString path;  // image: the resolved local file (empty: not loadable, e.g. a web URL)
        QSizeF size;   // image, contents: size on screen
        struct Entry   // contents: a heading
        {
            qint64 offset = 0;
            int depth = 0;
            QString text;
        };
        std::vector<Entry> entries;
    };

    struct LineLayout
    {
        qint64 start = 0;      // offset of the first byte of the line
        qint64 contentEnd = 0; // offset of the line ending (or end of document)
        qint64 next = 0;       // offset of the next line
        qint64 decodedEnd = 0; // end of the laid out bytes (< contentEnd for over-long lines)
        bool hasEnding = false;
        QByteArray bytes;      // the laid out bytes, without line ending
        std::vector<DisplayUnit> units;
        std::vector<qreal> x;       // left edge of each unit, relative to its row
        std::vector<qreal> advance; // width of each unit
        std::vector<int> rowStarts{0}; // index of the first unit of each visual row
        bool caretShaped = false;      // rendered differently with the caret or the selection in it
        std::vector<qreal> rowIndents{0}; // x where each row starts (display formatting indents rows)
        std::vector<SpellWord> spellWords; // the words spell checking looks at
        std::vector<GrammarIssue> grammarIssues;
        std::vector<quint8> hidden;    // per unit: 0 shown, 1 censored, 2 blacked out (empty: none)
        std::vector<quint8> colors;    // per unit: 0 text, 1 + TokenKind, kBracketColor + depth (empty: all text)
        std::vector<quint8> styles;    // per unit: TokenStyle flags (empty: none)
        std::vector<quint8> sizes;     // per unit: heading level 1-6, drawn larger (empty: none)
        // Rendered view, per unit: 0 shown, 1 concealed (no width), 2 an image's first unit
        // (it has the image's width), 3 drawn over by an object (checkbox, bullet, rule). Empty: none.
        std::vector<quint8> concealed;
        std::vector<LayoutObject> objects;
        std::vector<int> rowHeights;     // per row in pixels (empty: all rows have the line height)
        std::vector<qreal> rowBaselines; // per row, from the row's top (empty: the font's ascent)
        int headingLevel = 0;            // a heading line: its level
        quint8 tint = 0;                 // StyleLineTint: 1 + TokenKind of the line's background, 0: none
        std::vector<ColorLiteral> colorLiterals; // color values, when previews or gutter colors are on
        qreal spacing = 0;               // rendered view: extra space above and below the line, in pixels
        std::vector<int> gapAfter;       // rendered view: units after a bullet or checkbox that get more room
        bool headingRule = false;        // a line under it (ATX headings of level 1 and 2)
        // Rendered view, the box or table the line belongs to (BlockDecoration).
        int block = -1;                  // BlockDecoration::Kind, -1: none
        bool blockFirst = false;         // the block's first line
        bool blockLast = false;          // the block's last line
        bool tableHeader = false;        // a table's first row
        bool tableSeparator = false;     // the |---| row (drawn as a line)
        QColor blockBackground;
        QColor blockBorder;
        QColor tableHeaderBackground;
        std::vector<qreal> tableColumns; // x of the column borders, first to last
        int gapTop = 0;                  // compare mode: filler rows above the line, in pixels
        int gapBottom = 0;               // ... and below the last line
        bool isConcealed(int unit) const { return !concealed.empty() && concealed[size_t(unit)] == 1; }
        // Per unit: 1 if it continues the character of the unit before (a grapheme
        // cluster such as an emoji with skin tone or e + combining accent). Such units
        // have no width and are no caret positions. Empty: every unit is a character.
        std::vector<quint8> joined;
        bool isJoined(int unit) const { return !joined.empty() && unit < int(joined.size()) && joined[size_t(unit)]; }
        // Folding inside a formatted line: per unit 0 shown, 1 the first folded unit (it
        // draws the "⋯ }" placeholder and is a caret position), 2 folded away. Empty: none.
        std::vector<quint8> collapsed;
        std::vector<std::pair<int, QString>> placeholders; // (first folded unit, text)
        int ghostRow = -1;  // the row that shows the inline preview, -1: none
        qreal ghostX = 0;   // where the preview starts in that row
        struct Inlay
        {
            int row;
            qreal x;
            qreal width;
            QString text;
            QColor color; // valid: a color swatch instead of text
        };
        std::vector<Inlay> inlays; // names of parameters, color swatches
        bool isFoldedAway(int unit) const
        {
            return !collapsed.empty() && unit < int(collapsed.size()) && collapsed[size_t(unit)] == 2;
        }

        int rowCount() const { return int(rowStarts.size()); }
        qreal rowIndent(int row) const { return rowIndents[size_t(row)]; }
        int rowBegin(int row) const { return rowStarts[size_t(row)]; }
        int rowEnd(int row) const { return row + 1 < rowCount() ? rowStarts[size_t(row) + 1] : int(units.size()); }
        int rowOfUnit(int unit) const;
        qreal rowWidth(int row) const;
    };

    // What the automatic occurrence highlighting searches for (empty: nothing).
    struct Occurrence
    {
        QByteArray needle;
        bool wholeWord = false;
    };

    LineLayout layoutLine(qint64 line) const;
    // The line containing `offset`, also where line numbers are not known yet.
    LineLayout layoutAt(qint64 offset) const;
    qint64 lineStartAt(qint64 offset) const;
    // Start of the next / previous visible line (skipping folded blocks), or -1.
    qint64 nextLineStart(const LineLayout &layout) const;
    qint64 previousLineStart(qint64 lineStart) const;
    static bool contains(const LineLayout &layout, qint64 offset);
    LineLayout layoutRange(qint64 start, qint64 next, bool hasEnding) const; // cached
    LineLayout layoutLineUncached(qint64 start, qint64 next, bool hasEnding) const;
    // The words spell checking looks at in one line and its grammar issues, with the
    // line's syntax tokens; shared by the layout and spellingIssues().
    void spellLine(qint64 start, QByteArrayView bytes, const std::vector<Token> &tokens, bool inCode,
                   std::vector<SpellWord> &words, std::vector<GrammarIssue> &grammar) const;
    // The highlighter of the line at `start` (a fenced code block's language), and whether it is code.
    SyntaxHighlighter *highlighterAt(qint64 start, bool *inCode) const;
    // The tokens of a line; parts in an embedded language in its colors.
    void highlightWithEmbedded(SyntaxHighlighter *highlighter, bool inCode, qint64 start, QByteArrayView line, std::vector<Token> &tokens) const;
    // Rendered view: heading sizes, concealed markup and objects of a laid out line.
    void applyRendering(LineLayout &layout, const std::vector<Token> &tokens, const LineFormat &lineFormat) const;
    // Row heights and baselines once the units have their places.
    void measureRows(LineLayout &layout) const;
    // boxes for code and quotes, tables with columns (after the line is laid out).
    void applyBlock(LineLayout &layout) const;
    const BlockDecoration *blockAt(qint64 offset) const;
    // Display formatting: rows of embedded languages (HTML's scripts and styles) added to the host's.
    void addEmbeddedBreaks(qint64 start, QByteArrayView line, const std::vector<Token> &tokens, std::vector<LineBreak> &breaks) const;
    QColor blockColor(const QColor &color) const; // a format's box color fitted to the theme
    // While the tree is analysed again: its blocks moved along with the edits since (bug 2026-11-22).
    std::vector<BlockDecoration> m_movedBlocks;
    bool m_blocksMoved = false;
    // Embedded languages, moved with the edits like the blocks until the next tree.
    const std::vector<EmbeddedRange> &embeddedParts() const;
    std::vector<EmbeddedRange> m_movedEmbedded;
    bool m_embeddedMoved = false;
    // The tinted object/section around the caret from the last current tree, moved with the edits
    // too, so the tint does not vanish on every key (bug 2026-11-25). start < 0: none.
    struct HeldContainer
    {
        qint64 start = -1;
        qint64 end = -1;
        bool closed = false;
    };
    HeldContainer m_heldContainer;
    bool blockRevealed(const BlockDecoration &block) const; // the caret is in it: markup shown
    SyntaxHighlighter *languageHighlighter(const QString &language) const;
    void paintBlockDecoration(QPainter &painter, const LineLayout &layout, int row, qreal originX, int y, int width) const;
    int rowHeight(const LineLayout &layout, int row) const
    {
        return layout.rowHeights.empty() ? m_lineHeight : layout.rowHeights[size_t(row)];
    }
    qreal rowBaseline(const LineLayout &layout, int row) const
    {
        return layout.rowBaselines.empty() ? m_ascent : layout.rowBaselines[size_t(row)];
    }
    static qreal headingScale(int level);
    QSizeF imageSize(const LayoutObject &object, qreal available) const;
    // A table of contents: its headings, its size and the heading at a point.
    std::vector<LayoutObject::Entry> contentsEntries() const;
    QSizeF contentsSize(const LayoutObject &object, qreal available) const;
    static int contentsEntryAt(const LayoutObject &object, const QRectF &rect, const QPointF &point, int lineHeight);
    QString resolvePath(const QString &target) const; // relative to the document
    // The whole lines the selection touches (at most 1 MB): their bytes and first offset.
    bool formatRequestText(QByteArray &text, qint64 &base) const;
    // Runs `command` on whole lines: the selection's (with `extend` -1/+1 one more line above/
    // below) or the whole document; replaces only the bytes that changed.
    bool editLineRange(bool wholeDocument, int extend,
                       const std::function<std::optional<FormatEdit>(const FormatRequest &)> &command);
    bool selectionSpansLines() const;
    // The object (image, checkbox) under a point of the viewport in the rendered view.
    std::optional<std::pair<LineLayout, LayoutObject>> objectAtPoint(const QPoint &point, QRectF *rect = nullptr) const;
    void paintObject(QPainter &painter, const LineLayout &layout, const LayoutObject &object, int row, qreal originX,
                     int y) const;
    qreal wrapWidth() const; // <= 0: no wrapping
    // Display formatting is on and the format supports it.
    bool formatting() const;
    // Lines can have several rows (word wrap or display formatting).
    bool rowsVary() const { return wrapWidth() > 0 || formatting() || m_diff != nullptr; }
    // Scrolls by visual rows (mouse wheel), also inside one long formatted line; a row
    // taller than a line (an image, a large heading) is passed in steps of one line height.
    void scrollRows(int rows);
    qreal unitAdvance(const DisplayUnit &unit, qreal x, quint8 style = 0, quint8 size = 0) const;
    // Bold, italic, ... for TokenStyle flags; `size` a heading level (0: normal size).
    QFont styledFont(quint8 style, quint8 size = 0) const;
    QString unitLabel(const DisplayUnit &unit) const;

    static int unitIndexAt(const LineLayout &layout, qint64 offset);
    // Moves a unit index off the inside of a grapheme cluster (forward: to its end).
    static int snapToCharacter(const LineLayout &layout, int unitIndex, bool forward);
    void markGraphemeClusters(LineLayout &layout) const;
    qreal clusterAdvance(const LineLayout &layout, int first) const;
    static qint64 boundaryOffset(const LineLayout &layout, int unitIndex);
    // Visual row and x position of a caret at `offset`.
    static std::pair<int, qreal> rowAndX(const LineLayout &layout, qint64 offset);
    // x of `offset` within `row`, clamped to the row.
    static qreal xInRow(const LineLayout &layout, int row, qint64 offset);
    static qint64 offsetAtRowX(const LineLayout &layout, int row, qreal x);
    qint64 offsetAtPoint(const QPoint &point) const;

    qint64 previousBoundary(qint64 position) const;
    qint64 nextBoundary(qint64 position) const;
    qint64 wordBoundary(qint64 position, int direction) const;

    void moveCaret(qint64 position, bool keepAnchor, bool keepDesiredX = false);
    void moveVertically(qint64 rows, bool keepAnchor);
    // Page Up/Down: the view scrolls by a page and the caret moves with it (same place on screen).
    void movePage(int direction, bool keepAnchor);
    void setCaretAfterEdit(qint64 position);
    void replaceSelection(const QByteArray &bytes);
    // Replaces bytes away from the caret (a clicked checkbox, a resized image) as one undo
    // step; the caret and the selection keep their place in the text.
    void replaceElsewhere(qint64 start, qint64 length, const QByteArray &bytes);
    void insertText(const QString &text);
    // Where a character typed at `caret` ends what it replaces: `caret` in insert mode or at
    // the end of a line, else the end of the next character.
    qint64 overwrittenEnd(qint64 caret) const;
    void insertNewline(bool softBreak = false);
    // Auto-Sign: the format's typing help, or false for the plain key.
    TypingContext typingContext(QByteArray &before, QByteArray &after, QByteArray &lineEnding,
                                QByteArray &indentUnit) const;
    bool applyTyping(const std::optional<TypingAction> &action);
    void requestCompletions(char32_t typed); // waits for a current structure tree if needed
    void computeCompletions(char32_t typed);
    void acceptCompletion(int index);
    void hideCompletions();
    // After typing; waits for a current structure tree if needed. `schemaOnly`: only what the
    // document's schema proposes (the caret put on an empty line).
    void requestInlineSuggestion(bool schemaOnly = false);
    void requestSchemaSuggestionOnEmptyLine();
    void computeInlineSuggestion();
    void setInlineSuggestion(const QByteArray &text, qsizetype replaceAfter, qsizetype caret = -1, const QString &display = {});
    // A suggestion of `source` ("format", "schema" or a plugin's id) goes through the plugins'
    // filters before it is shown.
    void offerInlineSuggestion(const QByteArray &text, qsizetype replaceAfter, qsizetype caret, const QString &display,
                               const QString &source);
    InlineRequest inlineContext() const; // the text around the caret, for providers and filters
    bool ghostWanted() const; // grey suggestions can come: a format, or a plugin that suggests
    bool isShown(const SyntaxError &error) const;
    void clearHoverMark();
    void updateInlayHints();
    bool inlayHintsOnAllLines() const;
    std::vector<InlayHint> lineInlayHints(qint64 start, const QByteArray &line) const;
    QFont inlayFont() const;
    void clearInlineSuggestion();
    bool autoSignActive() const;
    QByteArray indentUnit() const; // one level, as used in the document (spaces or a tab)
    QByteArray tabText() const;    // what the Tab key inserts (EditorSettings::tabInserts)

    Occurrence currentOccurrence() const;
    void paintRowBackground(QPainter &painter, const LineLayout &layout, int row, qreal originX, int y,
                            const Occurrence &occurrence) const;
    void paintPointer(QPainter &painter, const std::vector<QRectF> &rows) const;
    void paintRowText(QPainter &painter, const LineLayout &layout, int row, qreal originX, int y) const;
    // The object/array around the caret: tinted background, then its brackets.
    void paintBlock(QPainter &painter, const LineLayout &layout, int row, qreal originX, int y, qint64 start,
                    qint64 end, bool brackets, bool closed) const;
    void paintErrors(QPainter &painter, const LineLayout &layout, int row, qreal originX, int y) const;
    // ---- multiple cursors (EditorViewCursors.cpp)
    struct MultiCursor
    {
        qint64 anchor = 0;
        qint64 caret = 0;
        qreal desiredX = -1;
        bool primary = false;
        qint64 start() const { return std::min(anchor, caret); }
        qint64 end() const { return std::max(anchor, caret); }
    };
    struct CursorEdit
    {
        qint64 start = 0;
        qint64 end = 0;
        QByteArray text;
    };
    std::vector<MultiCursor> allCursors() const;
    void setCursors(std::vector<MultiCursor> all);
    bool handleMultiCursorKey(QKeyEvent *event);
    // One edit per cursor (in their order by position), applied as one undo step.
    void editAtCursors(const std::function<CursorEdit(const MultiCursor &cursor, int index)> &edit);
    void columnSelect(qint64 fromLine, qreal fromX, qint64 toLine, qreal toX);
    void moveColumnHead(int key);
    void paintSpelling(QPainter &painter, const LineLayout &layout, int row, qreal originX, int y) const;
    bool isSpellChecked(const LineLayout &layout, const SpellWord &word) const;
    QColor unitColor(quint8 code) const;
    // `foldRows`: per row 0 nothing, 1 an open block (⊟), 2 a folded block (⊞) inside a formatted line.
    struct GutterRow
    {
        qint64 line = 0;
        int row = 0;
        int y = 0;
        int height = 0;
        qreal baseline = 0; // from y
        bool error = false;
        bool bookmark = false;
        bool note = false; // the line has a note
        quint8 diff = 0;    // compare mode: 0 equal, 1 changed, 2 only on this side
        int gapTop = 0;     // filler above the row (pixels)
        int gapBottom = 0;  // filler below it
        quint8 fold = 0;    // 0 nothing, 1 an open block (⊟), 2 a folded block (⊞) inside a formatted line
        std::vector<QColor> colors; // CSS: the line's colors
    };
    void paintGutter(QPainter &painter, const std::vector<GutterRow> &rows, qint64 caretLine) const;

    void updateMetrics();
    void updateGutterWidth();
    void updateScrollBars();
    void updateMinimapGeometry();
    void ensureCaretVisible();
    void setTopPosition(qint64 line, int row);
    void setTop(qint64 lineStart, int row, int pixel = 0); // pixel: of that row scrolled out
    void syncScrollBar(); // the scroll bar shows m_topStart
    void restartBlinking();
    int fullyVisibleRows() const;
    int textAreaWidth() const;
    qreal textOriginX() const;
    void onContentsChanged();
    // Runs `change` on the fold model; keeps the top line and updates the view if it changed something.
    void changeFolds(const std::function<bool()> &change);
    void validateFolds(); // after a new structure tree: drop folds that are no longer regions
    QString foldPlaceholder(qint64 line) const;
    // The opening bracket at the end of `row` of a block that can be folded inside the line, or -1.
    qint64 inlineFoldableAt(const LineLayout &layout, int row) const;
    // The line layout and row under a point of the viewport.
    std::pair<LineLayout, int> rowAtPoint(const QPoint &point, int *rowTop = nullptr) const;
    bool foldInline(qint64 open, qint64 close);
    bool unfoldInline(const std::function<bool(qint64 open, qint64 close)> &which);
    void inlineFoldsChanged();
    qreal placeholderX(const LineLayout &layout) const;

    Document *m_document;
    EditorTheme m_theme;
    EditorSettings m_settings;     // in effect: the reading view changes some
    EditorSettings m_userSettings; // as setSettings() gave them
    EditorSettings effectiveSettings() const;
    void applySettings(const EditorSettings &settings);
    bool m_reading = false;
    bool m_readingGutter = true;
    bool bareGutter() const { return m_reading && (!m_readingGutter || !m_userSettings.readingLineNumbers); }
    bool showsMarkupAtCaret() const { return !m_printing && !m_reading; }
    MinimapView *m_minimap;
    NotesColumn *m_notesColumn;
    DisplayFilterSet *m_filters = nullptr;
    class BinaryAnalysis *m_binary = nullptr;
    std::shared_ptr<DiffDecorations> m_diff;
    std::vector<VersionChange> m_versionChanges;
    GutterToolTip m_gutterToolTip;
    qint64 m_gutterTipLine = -1; // the line a gutter tooltip is shown for
    std::optional<Pointer> m_pointer;
    mutable QRect m_pointerNote;
    std::vector<LineAnnotation> m_annotations;
    int m_annotationX = -1;     // the column's left edge, -1: none
    int m_annotationWidth = 0;
    QString m_annotationHover;  // the key under the mouse
    QPoint m_gutterTipPos;        // global
    // Compare mode: the line's background and changed words; filler areas.
    void paintDiff(QPainter &painter, const LineLayout &layout, qint64 line, int row, qreal originX, int y) const;
    void paintFiller(QPainter &painter, const QRect &rect) const;
    DocumentStructure *m_structure;
    OccurrenceCounter *m_occurrences = nullptr;
    std::unique_ptr<SyntaxHighlighter> m_highlighter;
    std::function<FormatPlugin *(const QString &)> m_languageFormats;
    mutable std::map<QString, std::unique_ptr<SyntaxHighlighter>> m_languageHighlighters;
    std::optional<Link> m_hoverLink; // the link under the mouse
    // Images in the rendered view: one is selected by a click (shows its resize handle),
    // dragging the handle resizes it (the format writes the new width into the markup).
    qint64 m_selectedImage = -1; // document offset of its markup, -1: none
    qint64 m_selectMark = -1;    // Begin/End Select: where it began, -1: not marking
    bool m_selectMarkColumn = false; // ... in column mode
    std::optional<Indentation> m_fixedIndentation;
    mutable std::optional<Indentation> m_detectedIndentation;
    mutable bool m_indentationDetected = false; // m_detectedIndentation is current
    mutable qint64 m_detectedAtSize = -1;       // the document's size at the last attempt
    int m_tabWidth = 0;                         // 0: the settings'
    std::vector<MultiCursor> m_extraCursors; // besides the caret/anchor
    bool m_lineDrag = false;                 // pressed in the line numbers: whole lines are selected
    qint64 m_lineDragStart = 0;              // the first line's start and the end of the line pressed
    qint64 m_lineDragEnd = 0;
    void selectLinesTo(const QPoint &point); // the lines from the pressed one to the one at point
    qint64 m_doubleClickAt = -1;             // when (ms since epoch) and where the last double click was,
    QPoint m_doubleClickPoint;               // so that a third click selects the line
    bool m_dragPending = false;              // pressed inside the selection: a drag may start
    QPoint m_dragFrom;
    bool m_dropDone = false;                 // a drag of ours was dropped into the same document
    qint64 m_dropCaret = -1;                 // where a drag over the view would drop (drawn as a caret)
    bool m_columnDrag = false;               // Alt+drag
    bool m_columnDragged = false;
    QPoint m_columnFrom;
    std::vector<MultiCursor> m_cursorsBeforeDrag;
    bool m_columnActive = false;             // Alt+Shift+arrows extend this column selection
    bool m_keepColumn = false;
    qint64 m_columnAnchorLine = 0;
    qreal m_columnAnchorX = 0;
    qint64 m_columnHeadLine = 0;
    qreal m_columnHeadX = 0;
    QPointer<SpellService> m_spell;
    mutable const FormatPlugin *m_spellWordsFormat = nullptr; // whose spelling words are in m_spellWordsOfFormat
    mutable QSet<QString> m_spellWordsOfFormat;               // lower case (plugin API 1.24)
    struct SpellRange
    {
        qint64 start = 0;
        qint64 end = 0;
        QString language;
    };
    std::vector<SpellRange> m_spellRanges;
    QMetaObject::Connection m_spellRangesConnection;
    SpellService::State spellState(const SpellWord &word) const;
    QMetaObject::Connection m_spellConnection;
    ContextMenuBuilder m_contextMenuBuilder;
    qint64 m_hoverEntry = -1;    // the table of contents entry under the mouse (its heading's offset)
    qint64 m_resizeImage = -1;   // the image being resized
    qreal m_resizeWidth = 0;     // its width on screen while dragging
    qint64 m_resizeLength = 0;   // ... and the length of its markup
    qreal m_resizeRatio = 1;     // height / width
    qreal m_resizeStartWidth = 0;
    qreal m_resizePressX = 0;
    mutable QHash<quint64, qreal> m_styledAdvanceCache;
    FoldingModel m_folds;
    CompletionPopup *m_completion = nullptr;
    CompletionResult m_completions;
    bool m_completionWanted = false; // a request waits for the structure tree
    char32_t m_completionTyped = 0;
    qint64 m_completionCaret = -1;
    InlineSuggestionProviders *m_inlineProviders = nullptr;
    bool m_ghostOffered = false; // a suggestion is in the filters
    QByteArray m_ghost;          // the inline preview as it would be inserted
    QString m_ghostText;         // ... as it is shown
    qsizetype m_ghostReplaceAfter = 0;
    qsizetype m_ghostCaret = -1; // where Tab leaves the caret inside the suggestion (-1: after it)
    // What the tooltip of the format points at (FormatPlugin::hoverInfo), and the line hovered.
    qint64 m_hoverMarkStart = -1;
    qint64 m_hoverMarkEnd = -1;
    qint64 m_hoverLineStart = -1;
    // Inlay hints of the caret's line (only in that mode; on every line they are part of each
    // line's layout). Held back while the mouse clicks, so a double-click hits the word it aimed at.
    qint64 m_inlayLineStart = -1;
    std::vector<InlayHint> m_inlays;
    bool m_inlayMousePressed = false;
    qint64 m_inlayReleasedAt = 0;
    bool m_inlayUpdateQueued = false;
    qint64 m_ghostOffset = -1;   // the caret it belongs to
    bool m_ghostWanted = false;  // a request waits for the structure tree
    bool m_ghostSchemaOnly = false; // the request asks only the schema
    quint64 m_ghostRequest = 0;  // answers of providers to older requests are ignored
    std::vector<std::pair<qint64, qint64>> m_inlineFolds; // (opening, closing bracket), sorted
    int m_foldMarginX = -1; // -1: no fold margin (no format)
    static constexpr quint8 kBracketColor = 64;

    qint64 m_caret = 0;
    qint64 m_anchor = 0;
    qreal m_desiredX = -1; // kept while moving up/down
    bool m_caretVisible = true;
    bool m_overwrite = false;
    QBasicTimer m_blinkTimer;

    // The view's top: the start offset of the first visible line, and how many of its rows
    // are scrolled out. An offset (not a line number), so the view can move in huge files
    // before their line index is complete.
    bool m_printing = false;
    QUrl m_linkBase; // see setLinkBase
    qint64 m_topStart = 0;
    int m_topRow = 0;
    int m_topPixel = 0;         // pixels of the top row scrolled out (a tall row; compare mode: scrollToLinePixel)
    int m_wheelRemainder = 0;   // wheel delta not yet scrolled (high-resolution wheels)
    bool m_settingTop = false;  // true while the scroll position is set programmatically
    qint64 m_visibleLines = 1;  // logical lines painted last time

    QFont m_baseFont; // font at 100 % zoom
    int m_zoomPercent = 100;
    int m_lineHeight = 1;
    qreal m_ascent = 0;
    qreal m_spaceWidth = 1;
    std::array<qreal, 128> m_asciiAdvance{};
    mutable QHash<char32_t, qreal> m_advanceCache;
    mutable QHash<QString, qreal> m_clusterAdvanceCache;
    QFont m_controlFont;
    // Control characters and invalid bytes: widths and their drawn boxes, made once.
    mutable std::array<qreal, 512> m_controlAdvance{}; // [invalid ? 256 : 0 + byte], 0: not measured yet
    mutable QHash<quint64, QPixmap> m_controlBoxes;     // (kind, byte, size) -> the box with its label
    // Line layouts, reused while nothing that shapes them changes. The stamp holds
    // what changes them: text, settings, structure, filters, folds, preview, font, width and
    // image sizes; a caret move in the rendered view drops the lines it touches.
    struct CachedLayout
    {
        qint64 next = 0;
        bool hasEnding = false;
        LineLayout layout;
    };
    mutable QHash<qint64, CachedLayout> m_layoutCache;
    mutable quint64 m_layoutCacheStamp = 0;
    mutable qint64 m_layoutCaret = 0; // the caret and anchor the cached layouts were made with
    mutable qint64 m_layoutAnchor = 0;
    quint64 m_layoutSerial = 0; // raised by every event that changes layouts
    quint64 layoutStamp() const;
    void invalidateLayouts() { ++m_layoutSerial; }
    int m_numbersWidth = 0;
    int m_gutterWidth = 0;
    mutable qreal m_widestLine = 0;

    static constexpr qint64 kMaxLayoutBytes = 1024 * 1024;
    static constexpr qint64 kMaxSchemaHintBytes = 4 * 1024 * 1024; // schema completion and tooltips read the whole text
    static constexpr qint64 kMaxLineOperationBytes = 16 * 1024 * 1024; // whole-document line operations
    static constexpr qint64 kLineEndProbeBytes = 64 * 1024;
    static constexpr int kPositionSteps = 1'000'000; // scroll bar resolution while indexing
    static constexpr int kTextMargin = 4;
    static constexpr int kChangeBarWidth = 4;
    static constexpr int kBookmarkWidth = 14; // the bookmark column left of the line numbers
    static constexpr int kColorColumnWidth = 14; // CSS, HTML, JS: the colors right of the line numbers
    int m_colorColumnWidth = 0;
    std::optional<bool> m_csvHeader;
    void paintStickyHeader(QPainter &painter, qint64 firstLineStart, qreal originX) const;
    bool gutterColorsShown() const;
    // The hints of the document's schema for a format, or nullopt without schema.
    std::optional<CompletionHints> schemaHints(const std::shared_ptr<const StructureTree> &tree) const;
public:
    // The colors written in the document (the first 8 MB), most used first (at most `max`); equal
    // colors count together whatever their notation.
    std::vector<std::pair<QColor, int>> documentColors(size_t max = 24) const;

private:
    void editGutterColor(qint64 lineStart, const std::vector<ColorLiteral> &literals, const QPoint &globalPosition);
    static constexpr int kFoldMarginWidth = 14;
};

} // namespace wplus
