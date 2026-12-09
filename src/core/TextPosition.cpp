#include "TextPosition.h"

#include "Document.h"
#include "LineDecoder.h"

#include <QTextBoundaryFinder>

#include <algorithm>
#include <vector>

namespace wplus {

namespace {

// Line `line` (from 1) decoded, with the byte offset of each UTF-16 unit; false beyond the end.
bool decodedLine(const Document &document, qint64 line, qint64 *start, QString *text, std::vector<qint32> *offsets)
{
    if (line < 1 || line > document.lineCount())
        return false;
    *start = document.lineStart(line - 1);
    const qint64 end = lineEndOffset(document, line);
    *text = decodeToString(document.read(*start, end - *start), document.textEncoding(), offsets);
    return true;
}

} // namespace

qint64 lineEndOffset(const Document &document, qint64 line)
{
    if (line < 1)
        return 0;
    if (line >= document.lineCount())
        return document.size();
    qint64 end = document.lineStart(line); // the next line's start
    const QByteArray breakBytes = document.read(std::max<qint64>(0, end - 2), std::min<qint64>(2, end));
    if (breakBytes.endsWith("\r\n"))
        end -= 2;
    else if (breakBytes.endsWith('\n') || breakBytes.endsWith('\r'))
        end -= 1;
    return end;
}

qint64 offsetOfLineColumn(const Document &document, qint64 line, qint64 column)
{
    if (document.isIndexing() && line > document.lineCount())
        return -1;
    if (line > document.lineCount())
        return document.size();
    line = std::max<qint64>(1, line);
    qint64 start = 0;
    QString text;
    std::vector<qint32> offsets;
    if (!decodedLine(document, line, &start, &text, &offsets))
        return document.size();
    if (column <= 1)
        return start;
    QTextBoundaryFinder graphemes(QTextBoundaryFinder::Grapheme, text);
    qint64 counted = 1;
    while (counted < column) {
        const qsizetype next = graphemes.toNextBoundary();
        if (next < 0)
            return start + offsets.back(); // beyond the line's end
        ++counted;
        if (counted == column)
            return start + offsets[size_t(next)];
    }
    return start + offsets.back();
}

std::pair<qint64, qint64> lineColumnOf(const Document &document, qint64 offset)
{
    offset = std::clamp<qint64>(offset, 0, document.size());
    const qint64 line0 = document.lineOfOffset(offset);
    if (line0 < 0)
        return {-1, -1};
    qint64 start = 0;
    QString text;
    std::vector<qint32> offsets;
    if (!decodedLine(document, line0 + 1, &start, &text, &offsets))
        return {line0 + 1, 1};
    const qint32 within = qint32(offset - start);
    QTextBoundaryFinder graphemes(QTextBoundaryFinder::Grapheme, text);
    qint64 column = 1;
    qsizetype boundary = 0;
    while ((boundary = graphemes.toNextBoundary()) >= 0 && offsets[size_t(boundary)] <= within)
        ++column;
    return {line0 + 1, column};
}

} // namespace wplus
