#include "HexView.h"

#include "EntropyBar.h"
#include "NotesColumn.h"

#include "BinaryAnalysis.h"

#include "core/ByteInspector.h"
#include "core/Document.h"
#include "core/LineDecoder.h"
#include "core/TextMarks.h"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMenu>
#include <QPainter>
#include <QScrollBar>
#include <QStyleHints>
#include <QToolTip>

#include <algorithm>
#include <cmath>

namespace wplus {

namespace {

// The editor's font, or the hex view's own (Preferences > View > Hex View).
QFont fixedFont(const EditorSettings &settings)
{
    const QString family = settings.hex.ownFont ? settings.hex.fontFamily : settings.fontFamily;
    const qreal size = settings.hex.ownFont ? settings.hex.fontPointSize : settings.fontPointSize;
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (family.isEmpty())
        font.setFamilies({QStringLiteral("Cascadia Mono"), QStringLiteral("Consolas"), QStringLiteral("DejaVu Sans Mono"),
                          QStringLiteral("Liberation Mono"), font.family()});
    else
        font.setFamilies({family});
    font.setPointSizeF(size);
    return font;
}

} // namespace

HexView::HexView(Document *document, QWidget *parent)
    : QAbstractScrollArea(parent)
    , m_document(document)
{
    setFocusPolicy(Qt::StrongFocus);
    viewport()->setCursor(Qt::IBeamCursor);
    viewport()->setAttribute(Qt::WA_OpaquePaintEvent);
    m_baseFont = fixedFont(m_settings);
    setFont(m_baseFont);
    updateMetrics();
    const auto changed = [this] {
        m_caret = std::min(m_caret, documentSize());
        m_anchor = std::min(m_anchor, documentSize());
        updateLayout();
        viewport()->update();
    };
    connect(m_document, &Document::contentsChanged, this, changed);
    // Highlights and bookmarks of the document are drawn here too.
    connect(m_document->marks(), &TextMarks::highlightsChanged, viewport(), [this] { viewport()->update(); });
    connect(m_document->marks(), &TextMarks::bookmarksChanged, viewport(), [this] { viewport()->update(); });
    // Notes.
    m_notesColumn = new NotesColumn(this);
    m_notesColumn->hide();
    m_notesColumn->setDocument(m_document);
    connect(m_notesColumn, &NotesColumn::noteActivated, this, [this](qint64 start, qint64 end) {
        setSelection(start, end);
        setFocus();
    });
    connect(m_notesColumn, &NotesColumn::editingChanged, this, [this] { updateEntropyBar(); });
    connect(m_document->marks(), &TextMarks::notesChanged, this, [this] {
        updateEntropyBar();
        viewport()->update();
    });
    connect(m_document->marks(), &TextMarks::notesMoved, viewport(), [this] { viewport()->update(); });
    connect(m_document->marks(), &TextMarks::markersChanged, viewport(), [this] { viewport()->update(); });
    connect(m_document->marks(), &TextMarks::markersMoved, viewport(), [this] { viewport()->update(); });
    connect(m_document, &Document::reset, this, [this, changed] {
        m_changed.clear();
        ++m_rowSerial;
        changed();
    });
    connect(m_document, &Document::textEdited, this, [this](qint64 position, qint64 removed, qint64 inserted, qint64) {
        trackEdit(position, removed, inserted);
        ++m_rowSerial; // the rows' pictures show the bytes
    });
    connect(m_document, &Document::modificationChanged, this, [this](bool modified) {
        if (!modified) { // saved (or undone to the saved state)
            m_changed.clear();
            ++m_rowSerial;
            viewport()->update();
        }
    });
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int value) {
        if (m_settingScroll)
            return;
        const qint64 rows = rowCount();
        const qint64 steps = std::max<qint64>(1, verticalScrollBar()->maximum());
        m_topRow = rows > kMaxScrollSteps ? qint64(double(value) / double(steps) * double(rows - visibleRows())) : value;
        viewport()->update();
        emit topRowChanged();
    });
    updateEntropyBar();
}

QStringList HexView::textCharsets()
{
    return {QString(),
            QStringLiteral("windows-1252"),
            QStringLiteral("iso-8859-1"),
            QStringLiteral("ibm437"),
            QStringLiteral("ibm850"),
            QStringLiteral("ibm273"),
            QStringLiteral("ibm037"),
            QStringLiteral("ibm1140"),
            QStringLiteral("ibm500")};
}

QString HexView::textCharsetName(const QString &key)
{
    const std::optional<TextEncoding> encoding = encodingFromKey(key);
    return encoding ? encodingName(*encoding) : QStringLiteral("ASCII");
}

void HexView::setSettings(const EditorSettings &settings)
{
    const bool fontChanged = fixedFont(settings) != fixedFont(m_settings);
    m_settings = settings;
    // The text column's characters: ASCII, or a single-byte code page / EBCDIC.
    const std::optional<TextEncoding> charset = encodingFromKey(m_settings.hex.textCharset);
    m_textEncoding = charset && (isByteCompatible(charset->encoding) || isEbcdic(charset->encoding)) && charset->encoding != Encoding::Utf8
                         ? std::optional(charset->encoding)
                         : std::nullopt;
    for (int byte = 0; byte < 256; ++byte) {
        const char32_t cp = m_textEncoding ? singleByteCodePoint(*m_textEncoding, quint8(byte)) : char32_t(byte < 0x80 ? byte : 0);
        const bool printable = cp >= 0x20 && cp != 0x7F && !(cp >= 0x80 && cp < 0xA0) && cp != 0xAD && cp < 0x10000;
        m_textChars[size_t(byte)] = printable ? char16_t(cp) : 0;
    }
    ++m_rowSerial;
    if (fontChanged) {
        m_baseFont = fixedFont(m_settings);
        setZoomPercent(m_zoomPercent);
        QFont zoomed = m_baseFont;
        zoomed.setPointSizeF(m_baseFont.pointSizeF() * m_zoomPercent / 100.0);
        setFont(zoomed);
    }
    updateEntropyBar();
    updateLayout();
    viewport()->update();
}

void HexView::updateEntropyBar()
{
    if (m_settings.hex.showEntropy && !m_entropy) {
        m_entropy = new EntropyBar(this);
        m_entropy->show();
    } else if (!m_settings.hex.showEntropy && m_entropy) {
        delete m_entropy;
        m_entropy = nullptr;
    }
    // Between the bytes and the scroll bar: the entropy bar, then the notes.
    const int entropy = m_entropy ? m_entropy->sizeHint().width() : 0;
    const int notes = m_notesColumn && notesColumnShown() ? std::max(120, m_settings.notesWidth) : 0;
    setViewportMargins(0, 0, entropy + notes, 0);
    const QRect area = viewport()->geometry();
    if (m_entropy)
        m_entropy->setGeometry(area.right() + 1, area.top(), entropy, area.height());
    if (!m_notesColumn)
        return;
    if (notes > 0) {
        m_notesColumn->setGeometry(area.right() + 1 + entropy, area.top(), notes, area.height());
        m_notesColumn->show();
    } else {
        m_notesColumn->hide();
    }
}

bool HexView::notesColumnShown() const
{
    return m_notesColumn->isEditing() || (m_settings.showNotes && !m_document->marks()->notes().empty());
}

QString HexView::addNote(const QString &author)
{
    const QString id = m_notesColumn->addNote(selectionStart(), selectionEnd(), author);
    viewport()->update();
    return id;
}

void HexView::scrollToOffset(qint64 offset)
{
    setTopRow(offset / m_bytesPerRow - visibleRows() / 2);
}

void HexView::setBinaryAnalysis(BinaryAnalysis *analysis)
{
    if (m_binary)
        disconnect(m_binary, nullptr, this, nullptr);
    m_binary = analysis;
    if (m_binary)
        connect(m_binary, &BinaryAnalysis::changed, viewport(), qOverload<>(&QWidget::update));
    viewport()->update();
}

void HexView::setZoomPercent(int percent)
{
    percent = std::clamp(percent, 40, 400);
    if (percent == m_zoomPercent && font().pointSizeF() == m_baseFont.pointSizeF() * percent / 100.0)
        return;
    m_zoomPercent = percent;
    QFont zoomed = m_baseFont;
    zoomed.setPointSizeF(m_baseFont.pointSizeF() * percent / 100.0);
    setFont(zoomed); // FontChange -> updateMetrics()
}

void HexView::changeEvent(QEvent *event)
{
    QAbstractScrollArea::changeEvent(event);
    if (event->type() == QEvent::FontChange)
        updateMetrics();
}

void HexView::updateMetrics()
{
    ++m_rowSerial;
    const QFontMetricsF metrics(font());
    m_charWidth = metrics.horizontalAdvance(QLatin1Char('0'));
    m_lineHeight = std::max(1, int(std::ceil(metrics.height())));
    m_ascent = metrics.ascent();
    updateLayout();
    viewport()->update();
}

qint64 HexView::documentSize() const
{
    return m_document->size();
}

int HexView::offsetDigits() const
{
    const qint64 size = std::max<qint64>(documentSize(), 1);
    if (m_settings.hex.decimalOffsets)
        return std::max(8, int(QString::number(size).size()));
    return std::max(8, int(QString::number(size, 16).size()));
}

QString HexView::offsetText(qint64 offset) const
{
    if (m_settings.hex.decimalOffsets)
        return QString::number(offset).rightJustified(offsetDigits(), QLatin1Char('0'));
    QString text = QString::number(offset, 16).rightJustified(offsetDigits(), QLatin1Char('0'));
    return m_settings.hex.uppercase ? text.toUpper() : text;
}

qreal HexView::cellX(int index) const
{
    // Two digits per byte, a space between groups, one more after every 8 bytes.
    const int group = std::max(1, m_settings.hex.groupSize);
    const int spaces = index / group + (group < 8 ? index / 8 : 0);
    return (2 * index + spaces) * m_charWidth;
}

qreal HexView::hexWidth(int bytes) const
{
    return bytes <= 0 ? 0 : cellX(bytes - 1) + 2 * m_charWidth;
}

qreal HexView::rowWidth(int bytes) const
{
    qreal width = kMargin + offsetDigits() * m_charWidth + 2 * m_charWidth + hexWidth(bytes);
    if (m_settings.hex.showText)
        width += 2 * m_charWidth + bytes * m_charWidth;
    return width + kMargin;
}

int HexView::bytesPerRowFor(qreal width) const
{
    const int group = std::max(1, m_settings.hex.groupSize);
    int bytes = group;
    while (bytes + group <= 1024 && rowWidth(bytes + group) <= width)
        bytes += group;
    if (bytes >= 8)
        bytes -= bytes % 8; // whole blocks of 8 are easier to read
    return std::max(group, bytes);
}

void HexView::updateLayout()
{
    const HexSettings &hex = m_settings.hex;
    switch (hex.rowMode) {
    case HexRowMode::WindowWidth:
        m_bytesPerRow = bytesPerRowFor(viewport()->width());
        break;
    case HexRowMode::PageWidth:
        m_bytesPerRow = bytesPerRowFor(std::max(20, m_settings.pageWidthColumns) * m_charWidth);
        break;
    case HexRowMode::Fixed:
        m_bytesPerRow = std::clamp(hex.fixedBytesPerRow, 1, 1024);
        break;
    }
    m_hexX = kMargin + (offsetDigits() + 2) * m_charWidth;
    m_textX = m_hexX + hexWidth(m_bytesPerRow) + 2 * m_charWidth;

    // Horizontal scrolling only when the rows are wider than the window.
    const int overflow = int(std::ceil(rowWidth(m_bytesPerRow))) - viewport()->width();
    horizontalScrollBar()->setRange(0, std::max(0, overflow));
    horizontalScrollBar()->setPageStep(viewport()->width());
    setHorizontalScrollBarPolicy(overflow > 0 ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);

    m_topRow = std::clamp<qint64>(m_topRow, 0, std::max<qint64>(0, rowCount() - 1));
    syncScrollBar();
}

qint64 HexView::rowCount() const
{
    // One row more when the last one is full: the caret can stand after the last byte.
    return documentSize() / m_bytesPerRow + 1;
}

int HexView::visibleRows() const
{
    return std::max(1, (viewport()->height() - m_lineHeight) / m_lineHeight); // without the header
}

void HexView::syncScrollBar()
{
    m_settingScroll = true;
    QScrollBar *bar = verticalScrollBar();
    const qint64 last = std::max<qint64>(0, rowCount() - visibleRows());
    if (last > kMaxScrollSteps) {
        bar->setRange(0, kMaxScrollSteps);
        bar->setValue(int(double(m_topRow) / double(last) * kMaxScrollSteps));
    } else {
        bar->setRange(0, int(last));
        bar->setValue(int(m_topRow));
    }
    bar->setPageStep(visibleRows());
    bar->setSingleStep(1);
    m_settingScroll = false;
}

void HexView::setTopRow(qint64 row)
{
    const qint64 old = m_topRow;
    m_topRow = std::clamp<qint64>(row, 0, std::max<qint64>(0, rowCount() - visibleRows()));
    syncScrollBar();
    viewport()->update();
    if (m_topRow != old)
        emit topRowChanged();
}

void HexView::setTopOffset(qint64 offset)
{
    setTopRow(std::max<qint64>(0, offset) / m_bytesPerRow);
}

void HexView::setDiffMarks(std::vector<DiffMark> marks)
{
    m_diffMarks = std::move(marks);
    const auto current = std::find_if(m_diffMarks.begin(), m_diffMarks.end(), [](const DiffMark &mark) { return mark.current; });
    m_currentDiffMark = current == m_diffMarks.end() ? -1 : int(current - m_diffMarks.begin());
    viewport()->update();
}

void HexView::scrollContentsBy(int, int)
{
    viewport()->update();
}

void HexView::resizeEvent(QResizeEvent *event)
{
    QAbstractScrollArea::resizeEvent(event);
    updateEntropyBar();
    const qint64 caretRow = m_caret / m_bytesPerRow;
    const bool caretShown = caretRow >= m_topRow && caretRow < m_topRow + visibleRows();
    updateLayout();
    if (caretShown)
        ensureCaretVisible(); // a new row width moves the caret's row
}

// ---------------------------------------------------------------- caret and selection

void HexView::setSelection(qint64 anchor, qint64 caret)
{
    m_lowNibble = false;
    const qint64 size = documentSize();
    m_anchor = std::clamp<qint64>(anchor, 0, size);
    m_caret = std::clamp<qint64>(caret, 0, size);
    ensureCaretVisible();
    viewport()->update();
    emit caretPositionChanged();
}

void HexView::moveCaret(qint64 position, bool keepAnchor)
{
    m_lowNibble = false;
    m_caret = std::clamp<qint64>(position, 0, documentSize());
    if (!keepAnchor)
        m_anchor = m_caret;
    ensureCaretVisible();
    viewport()->update();
    emit caretPositionChanged();
}

void HexView::ensureCaretVisible()
{
    const qint64 row = m_caret / m_bytesPerRow;
    if (row < m_topRow)
        setTopRow(row);
    else if (row >= m_topRow + visibleRows())
        setTopRow(row - visibleRows() + 1);
    // Horizontally (fixed wide rows).
    if (horizontalScrollBar()->maximum() > 0) {
        const int index = int(m_caret % m_bytesPerRow);
        const qreal x = m_textActive ? m_textX + index * m_charWidth : m_hexX + cellX(index);
        QScrollBar *bar = horizontalScrollBar();
        if (x < bar->value() + m_hexX)
            bar->setValue(int(std::max<qreal>(0, x - m_hexX)));
        else if (x + 3 * m_charWidth > bar->value() + viewport()->width())
            bar->setValue(int(x + 3 * m_charWidth - viewport()->width()));
    }
}

void HexView::setTextColumnActive(bool active)
{
    if (!m_settings.hex.showText)
        active = false;
    if (active != m_textActive) {
        m_textActive = active;
        viewport()->update();
    }
}

QByteArray HexView::selectedBytes(qint64 maxBytes) const
{
    const qint64 length = selectionEnd() - selectionStart();
    if (length <= 0 || length > maxBytes)
        return {};
    return m_document->read(selectionStart(), length);
}

void HexView::selectAll()
{
    setSelection(0, documentSize());
}

void HexView::copy()
{
    copy(m_textActive ? CopyFormat::Text : CopyFormat::Hex);
}

void HexView::copy(CopyFormat format)
{
    QString text;
    if (format == CopyFormat::Offset) {
        text = QStringLiteral("0x") + QString::number(m_caret, 16).toUpper();
    } else {
        const QByteArray bytes = hasSelection() ? selectedBytes() : m_document->read(m_caret, 1);
        switch (format) {
        case CopyFormat::Hex:
            text = hexString(bytes, m_settings.hex.uppercase);
            break;
        case CopyFormat::Text:
            if (m_textEncoding) { // what the text column shows
                for (const char c : bytes)
                    text += QChar(char16_t(singleByteCodePoint(*m_textEncoding, quint8(c))));
            } else {
                text = decodeToString(bytes, m_document->textEncoding());
            }
            break;
        case CopyFormat::CArray:
            text = cArray(bytes);
            break;
        case CopyFormat::Offset:
            break;
        }
    }
    QGuiApplication::clipboard()->setText(text);
}

// ---------------------------------------------------------------- editing

void HexView::setOverwriteMode(bool overwrite)
{
    if (overwrite == m_overwrite)
        return;
    m_overwrite = overwrite;
    m_lowNibble = false;
    viewport()->update();
    emit overwriteModeChanged();
}

bool HexView::writeBytes(const QByteArray &bytes)
{
    if (m_document->isReadOnly() || bytes.isEmpty())
        return false;
    qint64 at = selectionStart();
    qint64 replaced = 0;
    if (hasSelection() && !m_overwrite)
        replaced = selectionEnd() - selectionStart(); // insert mode: the selection is replaced
    else if (m_overwrite)
        replaced = std::min<qint64>(bytes.size(), documentSize() - at); // over the bytes there
    m_document->breakUndoGroup();
    m_document->replace(at, replaced, bytes);
    m_document->breakUndoGroup();
    at += bytes.size();
    m_lowNibble = false;
    m_anchor = m_caret = std::min(at, documentSize());
    ensureCaretVisible();
    viewport()->update();
    emit caretPositionChanged();
    return true;
}

bool HexView::removeBytes(qint64 from, qint64 to)
{
    from = std::clamp<qint64>(from, 0, documentSize());
    to = std::clamp<qint64>(to, from, documentSize());
    if (m_document->isReadOnly() || to <= from)
        return false;
    m_document->breakUndoGroup();
    m_document->replace(from, to - from, {});
    m_document->breakUndoGroup();
    m_lowNibble = false;
    m_anchor = m_caret = from;
    ensureCaretVisible();
    viewport()->update();
    emit caretPositionChanged();
    return true;
}

void HexView::typeDigit(int value)
{
    if (m_document->isReadOnly())
        return;
    if (m_lowNibble) {
        // The second digit completes the byte; the caret moves on.
        const quint8 byte = quint8(m_document->read(m_caret, 1).append(char(0)).at(0));
        m_document->replace(m_caret, 1, QByteArray(1, char((byte & 0xF0) | value)));
        m_lowNibble = false;
        m_anchor = m_caret = std::min(m_caret + 1, documentSize());
    } else {
        if (hasSelection() && !m_overwrite) {
            m_document->breakUndoGroup();
            m_document->replace(selectionStart(), selectionEnd() - selectionStart(), {});
        }
        m_anchor = m_caret = selectionStart();
        m_document->breakUndoGroup(); // one undo step per byte
        if (m_overwrite && m_caret < documentSize()) {
            const quint8 byte = quint8(m_document->read(m_caret, 1).append(char(0)).at(0));
            m_document->replace(m_caret, 1, QByteArray(1, char((value << 4) | (byte & 0x0F))));
        } else {
            m_document->replace(m_caret, 0, QByteArray(1, char(value << 4)));
        }
        m_lowNibble = true;
    }
    ensureCaretVisible();
    viewport()->update();
    emit caretPositionChanged();
}

void HexView::trackEdit(qint64 position, qint64 removed, qint64 inserted)
{
    // Ranges after the edit move; the edited bytes are changed.
    const qint64 delta = inserted - removed;
    std::vector<std::pair<qint64, qint64>> ranges;
    for (auto [from, to] : m_changed) {
        if (to <= position) {
            ranges.emplace_back(from, to);
        } else if (from >= position + removed) {
            ranges.emplace_back(from + delta, to + delta);
        } else { // overlaps the removed bytes: keep what is outside
            if (from < position)
                ranges.emplace_back(from, position);
            if (to > position + removed)
                ranges.emplace_back(position + inserted, to + delta);
        }
    }
    if (inserted > 0)
        ranges.emplace_back(position, position + inserted);
    std::sort(ranges.begin(), ranges.end());
    m_changed.clear();
    for (const auto &range : ranges) {
        if (!m_changed.empty() && range.first <= m_changed.back().second)
            m_changed.back().second = std::max(m_changed.back().second, range.second);
        else
            m_changed.push_back(range);
    }
}

bool HexView::isChanged(qint64 offset) const
{
    const auto it = std::upper_bound(m_changed.begin(), m_changed.end(), offset,
                                     [](qint64 value, const std::pair<qint64, qint64> &range) { return value < range.first; });
    return it != m_changed.begin() && offset < std::prev(it)->second;
}

void HexView::cut()
{
    if (!hasSelection() || m_document->isReadOnly())
        return;
    copy();
    removeBytes(selectionStart(), selectionEnd());
}

void HexView::paste()
{
    const QString text = QGuiApplication::clipboard()->text();
    if (text.isEmpty())
        return;
    if (!m_textActive) {
        if (const auto bytes = bytesFromHex(text)) {
            writeBytes(*bytes);
            return;
        }
    }
    writeBytes(m_document->encodeText(text));
}

// ---------------------------------------------------------------- geometry

QRect HexView::byteRect(qint64 offset, bool textColumn) const
{
    const qint64 row = offset / m_bytesPerRow;
    const int index = int(offset % m_bytesPerRow);
    const qreal scroll = horizontalScrollBar()->value();
    const int y = int((row - m_topRow) * m_lineHeight) + m_lineHeight; // below the header
    if (textColumn)
        return QRect(int(m_textX + index * m_charWidth - scroll), y, int(std::ceil(m_charWidth)), m_lineHeight);
    return QRect(int(m_hexX + cellX(index) - scroll), y, int(std::ceil(2 * m_charWidth)), m_lineHeight);
}

qint64 HexView::offsetAt(const QPoint &point, bool *textColumn) const
{
    const qreal x = point.x() + horizontalScrollBar()->value();
    const qint64 row = std::max<qint64>(0, m_topRow + (point.y() - m_lineHeight) / m_lineHeight + (point.y() < m_lineHeight ? -1 : 0));
    int index = 0;
    const bool inText = m_settings.hex.showText && x >= m_textX - m_charWidth;
    if (inText) {
        index = std::clamp(int((x - m_textX) / m_charWidth), 0, m_bytesPerRow - 1);
    } else {
        // The byte whose cell (with the space after it) holds x.
        const qreal local = x - m_hexX;
        for (index = m_bytesPerRow - 1; index > 0 && cellX(index) - m_charWidth / 2 > local; --index) {
        }
    }
    if (textColumn)
        *textColumn = inText;
    return std::min(row * m_bytesPerRow + index, documentSize());
}

QPixmap HexView::rowPixmap(qint64 row, QByteArrayView rowBytes) const
{
    const qreal ratio = devicePixelRatioF();
    quint64 stamp = m_rowSerial;
    const auto mix = [&stamp](quint64 value) { stamp = (stamp ^ value) * 0x100000001B3ULL; };
    mix(quint64(m_bytesPerRow));
    mix(quint64(ratio * 100));
    mix(quint64(m_charWidth * 64));
    mix(quint64(m_lineHeight));
    if (stamp != m_rowCacheStamp) {
        m_rowCache.clear();
        m_rowCacheStamp = stamp;
    }
    if (const auto it = m_rowCache.constFind(row); it != m_rowCache.cend())
        return *it;

    const qreal textOffset = m_textX - m_hexX;
    const qreal width = (m_settings.hex.showText ? textOffset + m_bytesPerRow * m_charWidth : hexWidth(m_bytesPerRow)) + m_charWidth;
    QPixmap pixmap((QSizeF(width, m_lineHeight) * ratio).toSize());
    pixmap.setDevicePixelRatio(ratio);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setFont(font());
    const QString digits = m_settings.hex.uppercase ? QStringLiteral("0123456789ABCDEF") : QStringLiteral("0123456789abcdef");
    const qint64 rowStart = row * m_bytesPerRow;
    const bool changedBytes = !m_changed.empty();
    // One text per run of bytes with the same color. In a fixed-width font the gaps between
    // the cells are whole characters, so spaces keep every byte in place.
    const auto draw = [&](bool hex) {
        QString run;
        int runStart = -1;
        QRgb runColor = 0;
        const auto flush = [&] {
            if (runStart >= 0) {
                painter.setPen(QColor::fromRgba(runColor));
                painter.drawText(QPointF(hex ? cellX(runStart) : textOffset + runStart * m_charWidth, m_ascent), run);
            }
            run.clear();
            runStart = -1;
        };
        for (int i = 0; i < int(rowBytes.size()); ++i) {
            const quint8 byte = quint8(rowBytes[i]);
            QRgb color = (hex ? byteColor(byte) : m_textChars[byte] ? m_theme.text : m_theme.hexZero).rgba();
            if (changedBytes && isChanged(rowStart + i))
                color = m_theme.hexChanged.rgba();
            if (runStart >= 0 && color != runColor)
                flush();
            if (runStart < 0) {
                runStart = i;
                runColor = color;
            } else if (hex) {
                run += QString(int(std::lround((cellX(i) - cellX(i - 1)) / m_charWidth)) - 2, QLatin1Char(' '));
            }
            if (hex) {
                run += digits[byte >> 4];
                run += digits[byte & 0xF];
            } else {
                run += m_textChars[byte] ? QChar(m_textChars[byte]) : QLatin1Char('.');
            }
        }
        flush();
    };
    draw(true);
    if (m_settings.hex.showText)
        draw(false);
    painter.end();
    if (m_rowCache.size() >= 300)
        m_rowCache.clear();
    m_rowCache.insert(row, pixmap);
    return pixmap;
}

QColor HexView::byteColor(quint8 byte) const
{
    if (byte == 0)
        return m_theme.hexZero;
    if (byte < 0x20 || byte == 0x7F)
        return m_theme.hexControl;
    if (byte >= 0x80)
        return m_theme.hexHigh;
    return m_theme.text;
}

// ---------------------------------------------------------------- painting

void HexView::paintEvent(QPaintEvent *)
{
    QPainter painter(viewport());
    const QRect area = viewport()->rect();
    painter.fillRect(area, m_theme.background);
    painter.setFont(font());
    const qreal scroll = horizontalScrollBar()->value();
    const int rows = visibleRows() + 1;
    const qint64 firstByte = m_topRow * m_bytesPerRow;
    const QByteArray bytes = m_document->read(firstByte, std::min<qint64>(qint64(rows) * m_bytesPerRow, documentSize() - firstByte));
    const qint64 caretRow = m_caret / m_bytesPerRow;
    const int caretIndex = int(m_caret % m_bytesPerRow);
    const qreal offsetRight = kMargin + offsetDigits() * m_charWidth;
    const QString digits = m_settings.hex.uppercase ? QStringLiteral("0123456789ABCDEF") : QStringLiteral("0123456789abcdef");
    const bool focused = hasFocus();
    // The field at the caret of a binary format, drawn strong in both columns.
    const bool sections = m_binary && m_binary->structure() && m_settings.binarySections;
    if (sections) // a large file: the parts of the shown piece
        m_binary->show(firstByte, std::min(documentSize(), firstByte + qint64(rows) * m_bytesPerRow));
    const int caretField = sections ? m_binary->fieldAt(m_caret) : -1;
    const qint64 caretFieldStart = caretField >= 0 ? m_binary->structure()->regions[size_t(caretField)].start : 0;
    const qint64 caretFieldEnd = caretField >= 0 ? m_binary->structure()->regions[size_t(caretField)].end : 0;
    const BinaryCategory caretFieldCategory = m_binary ? m_binary->categoryOf(caretField) : BinaryCategory::Other;

    // Rows: current row, selection, bytes, caret.
    for (int r = 0; r < rows; ++r) {
        const qint64 row = m_topRow + r;
        const qint64 rowStart = row * m_bytesPerRow;
        if (rowStart > documentSize())
            break;
        const int y = m_lineHeight * (r + 1);
        const qreal baseline = y + m_ascent;
        if (row == caretRow && m_settings.highlightCurrentLine && !hasSelection())
            painter.fillRect(QRectF(0, y, area.width(), m_lineHeight), m_theme.currentLine);
        const int count = int(std::clamp<qint64>(documentSize() - rowStart, 0, m_bytesPerRow));
        const auto cells = [&](qint64 from, qint64 to, const QColor &color) {
            const int a = int(std::max(from, rowStart) - rowStart);
            const int b = int(std::min(to, rowStart + count) - rowStart) - 1;
            if (a > b)
                return;
            const qreal right = b + 1 < count ? cellX(b + 1) : cellX(b) + 2 * m_charWidth;
            painter.fillRect(QRectF(m_hexX + cellX(a) - scroll, y, right - cellX(a), m_lineHeight), color);
            if (m_settings.hex.showText)
                painter.fillRect(QRectF(m_textX + a * m_charWidth - scroll, y, (b - a + 1) * m_charWidth, m_lineHeight), color);
        };
        // Sections of a binary format: subtle colors; the field at the caret: strong.
        if (sections) {
            for (const BinaryAnalysis::Segment &segment : m_binary->segmentsIn(rowStart, rowStart + count))
                cells(segment.start, segment.end, m_theme.binaryColor(segment.category, false, segment.alternate));
            if (caretField >= 0)
                cells(caretFieldStart, caretFieldEnd, m_theme.binaryColor(caretFieldCategory, true));
        }
        // A comparison: differing bytes; where the other side has bytes this one
        // lacks, a bar between two bytes.
        if (!m_diffMarks.empty()) {
            auto it = std::partition_point(m_diffMarks.begin(), m_diffMarks.end(),
                                           [rowStart](const DiffMark &mark) { return std::max(mark.end, mark.start + 1) <= rowStart; });
            for (; it != m_diffMarks.end() && it->start <= rowStart + count; ++it) {
                const QColor color = it->kind == DiffMark::Kind::Deleted   ? m_theme.diffDeleted
                                     : it->kind == DiffMark::Kind::Inserted ? m_theme.diffInserted
                                     : it->kind == DiffMark::Kind::Moved    ? m_theme.diffFiller
                                                                            : m_theme.diffChangedWord;
                if (it->end > it->start) {
                    cells(it->start, it->end, color);
                    continue;
                }
                if (it->start < rowStart || (it->start == rowStart + count && count == m_bytesPerRow))
                    continue; // a gap at a row's end is drawn at the next row's start
                const int index = int(it->start - rowStart);
                const qreal hexX = index < count ? cellX(index) : cellX(std::max(0, count - 1)) + 2 * m_charWidth;
                const QColor bar = it->current ? m_theme.diffCurrent : m_theme.diffBar(false, false);
                painter.fillRect(QRectF(m_hexX + hexX - scroll - 2, y, 3, m_lineHeight), bar);
                if (m_settings.hex.showText)
                    painter.fillRect(QRectF(m_textX + index * m_charWidth - scroll - 1, y, 2, m_lineHeight), bar);
            }
        }
        // Highlights (Edit > Highlight), over the sections, under the selection.
        if (count > 0)
            for (const TextHighlight &highlight : m_document->marks()->highlightsIn(rowStart, rowStart + count))
                cells(highlight.start, highlight.end, m_theme.highlight[size_t(std::clamp(highlight.style, 0, 4))]);
        // Markers.
        if (count > 0)
            for (const TextNote *marker : m_document->marks()->markersIn(rowStart, rowStart + count))
                if (marker->end > marker->start)
                    cells(marker->start, marker->end, QColor::fromRgba(marker->color));
        // Noted bytes.
        if (count > 0)
            for (const TextNote *note : m_document->marks()->notesIn(rowStart, rowStart + count))
                if (note->end > note->start)
                    cells(note->start, note->end, m_theme.noteBackground);
        // The selection, as one block per column.
        const qint64 selectionFrom = std::max(selectionStart(), rowStart);
        const qint64 selectionTo = std::min(selectionEnd(), rowStart + count);
        if (hasSelection() && selectionFrom < selectionTo) {
            const int a = int(selectionFrom - rowStart);
            const int b = int(selectionTo - rowStart) - 1;
            painter.fillRect(QRectF(m_hexX + cellX(a) - scroll, y, cellX(b) + 2 * m_charWidth - cellX(a), m_lineHeight),
                             m_theme.selection);
            if (m_settings.hex.showText)
                painter.fillRect(QRectF(m_textX + a * m_charWidth - scroll, y, (b - a + 1) * m_charWidth, m_lineHeight),
                                 m_theme.selection);
        }
        // The bytes: a picture of the row, made once and reused while scrolling.
        if (count > 0)
            painter.drawPixmap(QPointF(m_hexX - scroll, y),
                               rowPixmap(row, QByteArrayView(bytes).sliced(qsizetype(r) * m_bytesPerRow, count)));
        // The current difference of a comparison: framed.
        if (m_currentDiffMark >= 0 && count > 0) {
            const DiffMark &mark = m_diffMarks[size_t(m_currentDiffMark)];
            if (mark.end > mark.start && mark.end > rowStart && mark.start < rowStart + count) {
                const int a = int(std::max(mark.start, rowStart) - rowStart);
                const int b = int(std::min(mark.end, rowStart + count) - rowStart) - 1;
                painter.setPen(QPen(m_theme.diffCurrent, 1));
                painter.setBrush(Qt::NoBrush);
                const qreal right = b + 1 < count ? cellX(b + 1) : cellX(b) + 2 * m_charWidth;
                painter.drawRect(QRectF(m_hexX + cellX(a) - scroll, y, right - cellX(a), m_lineHeight).adjusted(0.5, 0.5, -0.5, -0.5));
                if (m_settings.hex.showText)
                    painter.drawRect(QRectF(m_textX + a * m_charWidth - scroll, y, (b - a + 1) * m_charWidth, m_lineHeight)
                                         .adjusted(0.5, 0.5, -0.5, -0.5));
            }
        }
        // Labels from a disassembler: a corner mark on their first byte.
        if (!m_labels.empty() && count > 0) {
            auto it = std::lower_bound(m_labels.begin(), m_labels.end(), rowStart,
                                       [](const Label &label, qint64 offset) { return label.offset < offset; });
            for (; it != m_labels.end() && it->offset < rowStart + count; ++it) {
                const int index = int(it->offset - rowStart);
                const qreal size = std::max<qreal>(4, m_lineHeight / 3.0);
                const auto corner = [&](qreal x) {
                    const QPointF points[] = {{x, qreal(y)}, {x + size, qreal(y)}, {x, y + size}};
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(m_theme.bookmark);
                    painter.drawPolygon(points, 3);
                };
                corner(m_hexX + cellX(index) - scroll);
                if (m_settings.hex.showText)
                    corner(m_textX + index * m_charWidth - scroll);
            }
            painter.setBrush(Qt::NoBrush);
        }
        // The byte at the caret: filled in the active column, framed in the other one.
        if (row == caretRow) {
            const QRectF hexCell(m_hexX + cellX(caretIndex) - scroll, y, 2 * m_charWidth, m_lineHeight);
            const QRectF textCell(m_textX + caretIndex * m_charWidth - scroll, y, m_charWidth, m_lineHeight);
            QColor fill = m_theme.hexCaret;
            fill.setAlpha(focused ? 255 : 110);
            painter.setPen(QPen(m_theme.hexCaret, 1));
            painter.setBrush(Qt::NoBrush);
            // Overwrite mode: a filled cell; insert mode: a bar before the byte.
            const auto mark = [&](const QRectF &cell) {
                if (m_overwrite)
                    painter.fillRect(cell, fill);
                else
                    painter.fillRect(QRectF(cell.left() - 1, cell.top(), 2, cell.height()), fill);
            };
            if (!m_textActive || !m_settings.hex.showText) {
                mark(hexCell);
                if (m_lowNibble) // the second digit comes next
                    painter.fillRect(QRectF(hexCell.left() + m_charWidth, hexCell.bottom() - 2, m_charWidth, 2),
                                     m_overwrite ? m_theme.background : m_theme.hexCaret);
                if (m_settings.hex.showText)
                    painter.drawRect(textCell.adjusted(0.5, 0.5, -0.5, -0.5));
            } else {
                mark(textCell);
                painter.drawRect(hexCell.adjusted(0.5, 0.5, -0.5, -0.5));
            }
            // In a filled cell the byte is drawn again in the background color.
            if (m_overwrite && caretIndex < count) {
                const quint8 byte = quint8(bytes[qsizetype(r) * m_bytesPerRow + caretIndex]);
                painter.setPen(m_theme.background);
                if (!m_textActive || !m_settings.hex.showText)
                    painter.drawText(QPointF(hexCell.left(), baseline), QString(digits[byte >> 4]) + digits[byte & 0xF]);
                else
                    painter.drawText(QPointF(textCell.left(), baseline), m_textChars[byte] ? QString(QChar(m_textChars[byte])) : QStringLiteral("."));
            }
        }
    }

    // Lines between the columns.
    painter.setPen(QPen(m_theme.pageGuide, 0));
    const int hexLine = qRound(m_hexX - m_charWidth - scroll);
    painter.drawLine(hexLine, 0, hexLine, area.height());
    if (m_settings.hex.showText) {
        const int textLine = qRound(m_textX - m_charWidth - scroll);
        painter.drawLine(textLine, 0, textLine, area.height());
    }

    // The offset column stays in place when scrolling sideways.
    painter.fillRect(QRectF(0, 0, offsetRight + m_charWidth / 2, area.height()), m_theme.gutterBackground);
    const bool anyNotes = !m_document->marks()->notes().empty();
    std::vector<NotesColumn::Line> noteLines;
    for (int r = 0; r < rows; ++r) {
        const qint64 row = m_topRow + r;
        if (row * m_bytesPerRow > documentSize())
            break;
        painter.setPen(row == caretRow ? m_theme.currentLineNumber : m_theme.lineNumber);
        painter.drawText(QPointF(kMargin, m_lineHeight * (r + 1) + m_ascent), offsetText(row * m_bytesPerRow));
        // A bookmark's line starts in this row: a bar at the left edge.
        const auto &bookmarks = m_document->marks()->bookmarks();
        const qint64 rowStart = row * m_bytesPerRow;
        const auto it = std::lower_bound(bookmarks.begin(), bookmarks.end(), rowStart);
        if (it != bookmarks.end() && *it < rowStart + m_bytesPerRow)
            painter.fillRect(QRectF(0, m_lineHeight * (r + 1) + 1, kMargin - 2, m_lineHeight - 2), m_theme.bookmark);
        // A note in this row: a blue stripe at the offsets' right edge, also while the
        // notes column is hidden.
        const qint64 rowNext = std::min(rowStart + m_bytesPerRow, documentSize());
        if (anyNotes && !m_document->marks()->notesIn(rowStart, std::max(rowNext, rowStart + 1)).empty())
            painter.fillRect(QRectF(offsetRight + m_charWidth / 2 - 3, m_lineHeight * (r + 1), 3, m_lineHeight), m_theme.note);
        noteLines.push_back({rowStart, rowNext, m_lineHeight * (r + 1), m_lineHeight});
    }
    if (m_notesColumn->isVisible())
        m_notesColumn->setLines(std::move(noteLines));

    // The header: the position of each byte in its row; the caret's column stands out.
    painter.fillRect(QRectF(0, 0, area.width(), m_lineHeight), m_theme.gutterBackground);
    for (int i = 0; i < m_bytesPerRow; ++i) {
        const qreal x = m_hexX + cellX(i) - scroll;
        if (x > area.width())
            break;
        if (x + 2 * m_charWidth < offsetRight)
            continue;
        painter.setPen(i == caretIndex ? m_theme.currentLineNumber : m_theme.lineNumber);
        const QString label = m_settings.hex.decimalOffsets ? QString::number(i).rightJustified(2, QLatin1Char('0'))
                                                            : QString(digits[(i >> 4) & 0xF]) + digits[i & 0xF];
        painter.drawText(QPointF(x, m_ascent), label.right(2));
    }
    painter.setPen(m_theme.lineNumber);
    painter.drawText(QPointF(kMargin, m_ascent), tr("Offset"));
}

// ---------------------------------------------------------------- input

void HexView::setLabels(std::vector<Label> labels)
{
    m_labels = std::move(labels);
    viewport()->update();
}

QString HexView::labelAt(qint64 offset) const
{
    auto it = std::upper_bound(m_labels.begin(), m_labels.end(), offset,
                               [](qint64 at, const Label &label) { return at < label.offset; });
    if (it == m_labels.begin())
        return {};
    --it;
    const qint64 distance = offset - it->offset;
    return distance == 0 ? it->name : QStringLiteral("%1+0x%2").arg(it->name, QString::number(distance, 16).toUpper());
}

bool HexView::viewportEvent(QEvent *event)
{
    if (event->type() == QEvent::ToolTip && !m_labels.empty()) {
        auto *help = static_cast<QHelpEvent *>(event);
        const qreal offsetRight = kMargin + offsetDigits() * m_charWidth;
        const qint64 offset = help->pos().x() > offsetRight && help->pos().y() > m_lineHeight ? offsetAt(help->pos()) : -1;
        const QString label = offset >= 0 && offset < documentSize() ? labelAt(offset) : QString();
        if (label.isEmpty())
            QToolTip::hideText();
        else
            QToolTip::showText(help->globalPos(), label, viewport());
        return true;
    }
    return QAbstractScrollArea::viewportEvent(event);
}

bool HexView::event(QEvent *event)
{
    // Tab switches between the hex and the text column instead of moving the focus.
    if (event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        if (key->key() == Qt::Key_Tab || key->key() == Qt::Key_Backtab) {
            setTextColumnActive(!m_textActive);
            return true;
        }
    }
    return QAbstractScrollArea::event(event);
}

void HexView::keyPressEvent(QKeyEvent *event)
{
    if (event->matches(QKeySequence::Copy)) {
        copy();
        return;
    }
    if (event->matches(QKeySequence::SelectAll)) {
        selectAll();
        return;
    }
    if (event->matches(QKeySequence::Cut)) {
        cut();
        return;
    }
    if (event->matches(QKeySequence::Paste)) {
        paste();
        return;
    }
    switch (event->key()) {
    case Qt::Key_Insert:
        if (event->modifiers() == Qt::NoModifier) {
            setOverwriteMode(!m_overwrite);
            return;
        }
        break;
    case Qt::Key_Delete:
        if (hasSelection())
            removeBytes(selectionStart(), selectionEnd());
        else
            removeBytes(m_caret, m_caret + 1);
        return;
    case Qt::Key_Backspace:
        if (hasSelection())
            removeBytes(selectionStart(), selectionEnd());
        else if (m_overwrite)
            moveCaret(m_caret - 1, false); // overwrite mode keeps the size
        else
            removeBytes(m_caret - 1, m_caret);
        return;
    default:
        break;
    }
    // Typing: hex digits in the hex column, characters in the text column.
    const QString text = event->text();
    if (!text.isEmpty() && !(event->modifiers() & (Qt::ControlModifier | Qt::AltModifier)) && text.at(0).isPrint()) {
        if (m_textActive && m_textEncoding) { // the text column's code page: each character one byte
            QByteArray bytes;
            for (const QChar c : text) {
                const auto found = std::find(m_textChars.begin(), m_textChars.end(), c.unicode());
                if (found != m_textChars.end())
                    bytes.append(char(found - m_textChars.begin()));
            }
            if (!bytes.isEmpty())
                writeBytes(bytes);
        } else if (m_textActive) {
            writeBytes(m_document->encodeText(text));
        } else {
            bool ok = false;
            const int value = text.left(1).toInt(&ok, 16);
            if (ok)
                typeDigit(value);
        }
        return;
    }
    const bool shift = event->modifiers() & Qt::ShiftModifier;
    const bool control = event->modifiers() & Qt::ControlModifier;
    const qint64 page = qint64(std::max(1, visibleRows() - 1)) * m_bytesPerRow;
    const qint64 rowStart = m_caret - m_caret % m_bytesPerRow;
    switch (event->key()) {
    case Qt::Key_Left:
        moveCaret(m_caret - 1, shift);
        return;
    case Qt::Key_Right:
        moveCaret(m_caret + 1, shift);
        return;
    case Qt::Key_Up:
        if (control) {
            setTopRow(m_topRow - 1);
            return;
        }
        if (m_caret >= m_bytesPerRow)
            moveCaret(m_caret - m_bytesPerRow, shift);
        return;
    case Qt::Key_Down:
        if (control) {
            setTopRow(m_topRow + 1);
            return;
        }
        moveCaret(std::min(m_caret + m_bytesPerRow, documentSize()), shift);
        return;
    case Qt::Key_PageUp:
        setTopRow(m_topRow - visibleRows() + 1);
        moveCaret(std::max<qint64>(m_caret % m_bytesPerRow, m_caret - page), shift);
        return;
    case Qt::Key_PageDown:
        setTopRow(m_topRow + visibleRows() - 1);
        moveCaret(std::min(m_caret + page, documentSize()), shift);
        return;
    case Qt::Key_Home:
        moveCaret(control ? 0 : rowStart, shift);
        return;
    case Qt::Key_End:
        moveCaret(control ? documentSize() : std::min(rowStart + m_bytesPerRow - 1, documentSize()), shift);
        return;
    default:
        break;
    }
    QAbstractScrollArea::keyPressEvent(event);
}

void HexView::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return QAbstractScrollArea::mousePressEvent(event);
    const QPoint point = event->position().toPoint();
    // A click on an offset selects its row, dragging more rows, Shift+click from the anchor.
    if (point.x() < m_hexX - m_charWidth && point.y() >= m_lineHeight) {
        const qint64 start = offsetAt(QPoint(int(m_hexX), point.y())) / m_bytesPerRow * m_bytesPerRow;
        if (event->modifiers() & Qt::ShiftModifier) {
            m_rowDragStart = m_anchor;
            m_rowDragEnd = m_anchor;
        } else {
            m_rowDragStart = start;
            m_rowDragEnd = std::min(start + m_bytesPerRow, documentSize());
        }
        m_rowDrag = true;
        selectRowsTo(point);
        return;
    }
    bool textColumn = false;
    const qint64 offset = offsetAt(point, &textColumn);
    setTextColumnActive(textColumn);
    moveCaret(offset, event->modifiers() & Qt::ShiftModifier);
}

void HexView::mouseMoveEvent(QMouseEvent *event)
{
    if (!(event->buttons() & Qt::LeftButton))
        return;
    QPoint point = event->position().toPoint();
    // Dragging past the top or the bottom scrolls.
    if (point.y() < m_lineHeight)
        setTopRow(m_topRow - 1);
    else if (point.y() > viewport()->height())
        setTopRow(m_topRow + 1);
    point.setY(std::clamp(point.y(), m_lineHeight, std::max(m_lineHeight, viewport()->height() - 1)));
    if (m_rowDrag) {
        selectRowsTo(point);
        return;
    }
    // The selection ends after the byte under the mouse when dragging forward.
    qint64 offset = offsetAt(point);
    if (offset >= m_anchor)
        offset = std::min(offset + 1, documentSize());
    m_caret = offset;
    ensureCaretVisible();
    viewport()->update();
    emit caretPositionChanged();
}

void HexView::selectRowsTo(const QPoint &point)
{
    const qint64 start = offsetAt(QPoint(int(m_hexX), point.y())) / m_bytesPerRow * m_bytesPerRow;
    if (start >= m_rowDragStart)
        setSelection(m_rowDragStart, std::min(start + m_bytesPerRow, documentSize()));
    else
        setSelection(m_rowDragEnd, start);
}

void HexView::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton)
        m_rowDrag = false;
    QAbstractScrollArea::mouseReleaseEvent(event);
}

void HexView::mouseDoubleClickEvent(QMouseEvent *event)
{
    // A double click selects the run of bytes of the same kind (text, zeros, ...).
    const qint64 offset = offsetAt(event->position().toPoint());
    const qint64 from = std::max<qint64>(0, offset - 256);
    const QByteArray around = m_document->read(from, 512);
    const qsizetype at = offset - from;
    if (at >= around.size())
        return;
    const auto kind = [this](quint8 byte) { return byte == 0 ? 0 : m_textChars[byte] ? 1 : 2; };
    const int wanted = kind(quint8(around[at]));
    qsizetype first = at;
    qsizetype last = at + 1;
    while (first > 0 && kind(quint8(around[first - 1])) == wanted)
        --first;
    while (last < around.size() && kind(quint8(around[last])) == wanted)
        ++last;
    setSelection(from + first, from + last);
}

void HexView::wheelEvent(QWheelEvent *event)
{
    if (event->modifiers() & Qt::ControlModifier) {
        const int delta = event->angleDelta().y();
        if (delta != 0)
            emit zoomRequested(delta > 0 ? 1 : -1);
        event->accept();
        return;
    }
    const int delta = event->angleDelta().y();
    if (delta != 0 && !(event->modifiers() & Qt::ShiftModifier)) {
        m_wheelRemainder += delta;
        const int steps = m_wheelRemainder / 120;
        m_wheelRemainder %= 120;
        if (steps != 0)
            setTopRow(m_topRow - steps * QGuiApplication::styleHints()->wheelScrollLines());
        event->accept();
        return;
    }
    QAbstractScrollArea::wheelEvent(event);
}

void HexView::contextMenuEvent(QContextMenuEvent *event)
{
    QMenu menu(this);
    // A right click outside the selection moves the caret there first, as in the text editor.
    qint64 offset = m_caret;
    if (event->reason() == QContextMenuEvent::Mouse && event->pos().y() >= m_lineHeight && event->pos().x() >= m_hexX - m_charWidth) {
        offset = std::min(offsetAt(event->pos()), std::max<qint64>(0, documentSize() - 1));
        if (offset < selectionStart() || offset >= selectionEnd())
            setSelection(offset, offset);
    }
    fillContextMenu(&menu, offset);
    menu.exec(event->globalPos());
}

void HexView::fillContextMenu(QMenu *menu, qint64 offset)
{
    QMenu &menuRef = *menu;
    const bool editable = !m_document->isReadOnly();
    menuRef.addAction(tr("Cu&t"), this, &HexView::cut)->setEnabled(editable && hasSelection());
    menuRef.addAction(tr("&Paste"), this, &HexView::paste)->setEnabled(editable);
    menuRef.addSeparator();
    menuRef.addAction(tr("Copy as &Hex"), this, [this] { copy(CopyFormat::Hex); });
    menuRef.addAction(tr("Copy as &Text"), this, [this] { copy(CopyFormat::Text); });
    menuRef.addAction(tr("Copy as &C Array"), this, [this] { copy(CopyFormat::CArray); });
    menuRef.addAction(tr("Copy &Offset"), this, [this] { copy(CopyFormat::Offset); });
    menuRef.addSeparator();
    menuRef.addAction(tr("Select &All"), this, &HexView::selectAll);
    menuRef.addAction(tr("&Go to Offset..."), this, &HexView::goToRequested);
    if (m_menuBuilder)
        m_menuBuilder(menu, offset);
}

void HexView::setTheme(const EditorTheme &theme)
{
    m_theme = theme;
    m_notesColumn->setTheme(theme);
    viewport()->update();
    if (m_entropy)
        m_entropy->update();
}

void HexView::focusInEvent(QFocusEvent *event)
{
    QAbstractScrollArea::focusInEvent(event);
    viewport()->update();
}

void HexView::focusOutEvent(QFocusEvent *event)
{
    QAbstractScrollArea::focusOutEvent(event);
    viewport()->update();
}

} // namespace wplus
