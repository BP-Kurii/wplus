#pragma once

#include <functional>

#include "editor/wplus_editor_export.h"

#include "EditorSettings.h"
#include "EditorTheme.h"
#include "core/Encoding.h"

#include <QAbstractScrollArea>
#include <QFont>
#include <QHash>
#include <QPixmap>

#include <array>
#include <optional>
#include <vector>

class QMenu;

namespace wplus {

class Document;

// The hex view: a classic hex editor with an offset column, the bytes in hex and
// as text. A row holds as many bytes as the window or the page width allows, or a fixed
// number. It reads only the visible bytes from the document, so it opens huge files at
// once, and shows unsaved changes. Positions are byte offsets, like in EditorView, so both
// views of a document can share the caret and the selection.
class WPLUS_EDITOR_EXPORT HexView : public QAbstractScrollArea
{
    Q_OBJECT

public:
    explicit HexView(Document *document, QWidget *parent = nullptr);

    Document *document() const { return m_document; }
    const EditorTheme &theme() const { return m_theme; }
    void setTheme(const EditorTheme &theme);
    void setSettings(const EditorSettings &settings);
    // Colors the sections of a known binary format and the field at the caret; not owned.
    void setBinaryAnalysis(class BinaryAnalysis *analysis);
    const HexSettings &settings() const { return m_settings.hex; }
    void setZoomPercent(int percent);
    int zoomPercent() const { return m_zoomPercent; }

    int bytesPerRow() const { return m_bytesPerRow; }
    qint64 rowCount() const;
    qint64 topRow() const { return m_topRow; }
    int visibleRows() const;

    qint64 caretPosition() const { return m_caret; }
    qint64 anchorPosition() const { return m_anchor; }
    bool hasSelection() const { return m_anchor != m_caret; }
    qint64 selectionStart() const { return std::min(m_anchor, m_caret); }
    qint64 selectionEnd() const { return std::max(m_anchor, m_caret); }
    // Selects [anchor, caret) and scrolls the caret into view.
    void setSelection(qint64 anchor, qint64 caret);
    // Scrolls so that `offset` is in the middle, without moving the caret (the entropy bar).
    void scrollToOffset(qint64 offset);
    // The entropy bar, or nullptr when switched off (HexSettings::showEntropy).
    class EntropyBar *entropyBar() const { return m_entropy; }
    // Notes: the column beside the entropy bar, as in the text view.
    class NotesColumn *notesColumn() const { return m_notesColumn; }
    bool notesColumnShown() const;
    QString addNote(const QString &author); // on the selection or at the caret
    // Names from a disassembler's export at file offsets: a mark at each and
    // "name+0x12" in the tooltip of the bytes after it.
    struct Label
    {
        qint64 offset = 0;
        QString name;
    };
    void setLabels(std::vector<Label> labels); // sorted by offset
    const std::vector<Label> &labels() const { return m_labels; }
    // The label at or before `offset` with the distance ("main", "main+0x12"), or empty.
    QString labelAt(qint64 offset) const;
    // Scrolls so that the row of `offset` is the first one shown (comparisons keep two views level).
    void setTopOffset(qint64 offset);
    qint64 topOffset() const { return m_topRow * m_bytesPerRow; }
    // A binary comparison's marks, sorted by start: differing bytes in color; an empty
    // range is a bar where the other side has bytes this one lacks; `current` is framed.
    struct DiffMark
    {
        enum class Kind { Changed, Deleted, Inserted, Moved };
        qint64 start = 0;
        qint64 end = 0;
        Kind kind = Kind::Changed;
        bool current = false;
    };
    void setDiffMarks(std::vector<DiffMark> marks);
    const std::vector<DiffMark> &diffMarks() const { return m_diffMarks; }
    QByteArray selectedBytes(qint64 maxBytes = 16 * 1024 * 1024) const;
    // The caret works in the text column (true) or in the hex column (false).
    bool textColumnActive() const { return m_textActive; }
    // The character sets the text column offers (keys for HexSettings::textCharset; "" is ASCII).
    static QStringList textCharsets();
    static QString textCharsetName(const QString &key);
    void setTextColumnActive(bool active);

    // Editing. Overwrite mode (the default of hex editors) replaces the bytes at
    // the caret, insert mode puts new bytes between them; Insert switches.
    bool overwriteMode() const { return m_overwrite; }
    void setOverwriteMode(bool overwrite);
    // Writes bytes at the caret, or over/instead of the selection, as one undo step, and
    // moves the caret behind them. False if the document is read-only.
    bool writeBytes(const QByteArray &bytes);
    // True between the two hex digits of a byte being typed.
    bool atLowNibble() const { return m_lowNibble; }
    // Bytes changed since the document was opened or last saved (they are drawn in color).
    bool isChanged(qint64 offset) const;

    enum class CopyFormat { Hex, Text, CArray, Offset };
    void copy(CopyFormat format);

    // Geometry, also for tests: the cell of a byte (in the hex or the text column) in
    // viewport coordinates, and the byte under a point.
    QRect byteRect(qint64 offset, bool textColumn) const;
    qint64 offsetAt(const QPoint &point, bool *textColumn = nullptr) const;

    // More entries for the context menu: the window adds highlighting, bookmarks, the
    // data inspector and the plugins' entries below the hex view's own. `offset`: the byte
    // under the mouse (or the caret for the menu key).
    using ContextMenuBuilder = std::function<void(QMenu *menu, qint64 offset)>;
    void setContextMenuBuilder(ContextMenuBuilder builder) { m_menuBuilder = std::move(builder); }
    // The menu a right click at `offset` shows (tests).
    void fillContextMenu(QMenu *menu, qint64 offset);

public slots:
    void selectAll();
    void copy(); // as hex from the hex column, as text from the text column
    void cut();
    // Hex text in the hex column ("4A 50 FF"), else the clipboard text in the document's encoding.
    void paste();

signals:
    void caretPositionChanged();
    void zoomRequested(int steps); // Ctrl+mouse wheel
    void overwriteModeChanged();
    void goToRequested(); // "Go to Offset" in the context menu (the window shows its Go To dialog)
    void topRowChanged();  // scrolled

protected:
    bool event(QEvent *event) override;
    bool viewportEvent(QEvent *event) override; // tooltips of labels
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void changeEvent(QEvent *event) override;
    void scrollContentsBy(int dx, int dy) override;
    void keyPressEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

private:
    void updateMetrics();
    void updateLayout(); // bytes per row, column positions, scroll bars
    int bytesPerRowFor(qreal width) const;
    qreal rowWidth(int bytes) const; // offset column + hex + text, for `bytes` per row
    qreal cellX(int index) const;    // x of byte `index` of a row in the hex column, from its start
    qreal hexWidth(int bytes) const;
    int offsetDigits() const;
    QString offsetText(qint64 offset) const;
    void moveCaret(qint64 position, bool keepAnchor);
    void ensureCaretVisible();
    void setTopRow(qint64 row);
    void syncScrollBar();
    qint64 documentSize() const;
    QColor byteColor(quint8 byte) const;
    // The hex digits and text of a row, drawn once and reused until bytes or settings change.
    QPixmap rowPixmap(qint64 row, QByteArrayView rowBytes) const;
    void typeDigit(int value);         // a hex digit in the hex column
    bool removeBytes(qint64 from, qint64 to);
    void trackEdit(qint64 position, qint64 removed, qint64 inserted);

    Document *m_document;
    class BinaryAnalysis *m_binary = nullptr;
    class EntropyBar *m_entropy = nullptr;
    class NotesColumn *m_notesColumn = nullptr;
    std::vector<Label> m_labels;
    std::vector<DiffMark> m_diffMarks;
    int m_currentDiffMark = -1;
    void updateEntropyBar(); // made, removed and placed by the settings; places the notes column too
    EditorTheme m_theme;
    EditorSettings m_settings;
    QFont m_baseFont;
    int m_zoomPercent = 100;
    qreal m_charWidth = 8;
    int m_lineHeight = 16;
    qreal m_ascent = 12;
    int m_bytesPerRow = 16;
    qreal m_hexX = 0;  // start of the hex column (without horizontal scrolling)
    qreal m_textX = 0; // start of the text column
    qint64 m_topRow = 0;
    qint64 m_caret = 0;
    qint64 m_anchor = 0;
    bool m_textActive = false;
    bool m_overwrite = true;
    bool m_lowNibble = false; // the high digit of the byte at the caret was typed
    std::vector<std::pair<qint64, qint64>> m_changed; // changed byte ranges [from, to), sorted
    mutable QHash<qint64, QPixmap> m_rowCache;       // row -> its picture
    mutable quint64 m_rowCacheStamp = 0;
    quint64 m_rowSerial = 0;                          // raised when the pictures are stale
    std::array<char16_t, 256> m_textChars{};          // the text column's character per byte (0: '.')
    std::optional<Encoding> m_textEncoding;           // the text column's code page; nullopt: ASCII
    bool m_settingScroll = false;
    bool m_rowDrag = false;    // pressed in the offset column: whole rows are selected
    qint64 m_rowDragStart = 0; // the first row's start and the end of the row pressed
    qint64 m_rowDragEnd = 0;
    void selectRowsTo(const QPoint &point);
    int m_wheelRemainder = 0;

    ContextMenuBuilder m_menuBuilder;
    static constexpr int kMargin = 6;
    static constexpr int kMaxScrollSteps = 1 << 30; // larger row counts are scaled
};

} // namespace wplus
