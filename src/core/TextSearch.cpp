#include "TextSearch.h"

#include <algorithm>
#include <cstring>

namespace wplus::TextSearch {

namespace {

constexpr qint64 kChunk = 4 * 1024 * 1024;
constexpr qint64 kMaxLine = 4 * 1024 * 1024;
constexpr qint64 kBackwardStep = 64 * 1024;

// Literal patterns with line breaks: plain byte search over overlapping chunks.
void forEachSpanningMatch(const PieceTable &text, const SearchPattern &pattern, qint64 from, qint64 to,
                          const MatchCallback &onMatch, qint64 firstLine, std::stop_token stop,
                          const std::function<void(qint64)> &progress)
{
    const qint64 length = pattern.literalLength();
    // One byte before `from` gives the whole-word check its left neighbour.
    qint64 base = std::max<qint64>(0, from - 1);
    QByteArray buffer = text.read(base, kChunk);
    qint64 line = firstLine;
    qint64 counted = from - base; // newlines are counted from here
    qsizetype searchFrom = from - base;

    while (!stop.stop_requested()) {
        const qsizetype index = pattern.indexIn(buffer, searchFrom);
        const bool complete = base + buffer.size() >= text.size();
        // A match must be fully inside the buffer, plus its right neighbour unless the text ends.
        if (index >= 0 && (complete || index + length < buffer.size())) {
            const qint64 offset = base + index;
            if (offset >= to)
                return;
            line += std::count(buffer.cbegin() + counted, buffer.cbegin() + index, '\n');
            counted = index;
            if (!onMatch({offset, length, line, {}}))
                return;
            searchFrom = index + length;
            continue;
        }
        if (complete || base + buffer.size() >= to + length)
            return;
        // Keep the tail so matches across the chunk border are found.
        const qsizetype keep = std::min<qsizetype>(buffer.size(), length + 1);
        const qsizetype drop = buffer.size() - keep;
        line += std::count(buffer.cbegin() + std::min<qsizetype>(counted, drop), buffer.cbegin() + drop, '\n');
        counted = std::max<qsizetype>(0, counted - drop);
        searchFrom = std::max<qsizetype>(0, searchFrom - drop);
        base += drop;
        buffer = buffer.right(keep) + text.read(base + keep, kChunk);
        if (progress)
            progress(base);
    }
}

// Line breaks in [begin, end) (memchr is fast even in debug builds).
qint64 countNewlines(const char *begin, const char *end)
{
    qint64 count = 0;
    while (begin < end) {
        const void *found = std::memchr(begin, '\n', size_t(end - begin));
        if (!found)
            break;
        ++count;
        begin = static_cast<const char *>(found) + 1;
    }
    return count;
}

// Literal patterns without line breaks: whole blocks of complete lines are
// searched at once; line numbers are counted only up to each match.
void forEachLiteralMatch(const PieceTable &text, const SearchPattern &pattern, qint64 from, qint64 to,
                         const MatchCallback &onMatch, qint64 firstLine, std::stop_token stop,
                         const std::function<void(qint64)> &progress)
{
    const qint64 length = pattern.literalLength();
    qint64 line = firstLine;
    qint64 bufferStart = lineStart(text, from); // the buffer always starts at a line start
    qint64 readPosition = bufferStart;
    QByteArray buffer;
    while (!stop.stop_requested() && bufferStart < to) {
        const QByteArray chunk = text.read(readPosition, kChunk);
        readPosition += chunk.size();
        const bool atEnd = chunk.isEmpty() || readPosition >= text.size();
        buffer.append(chunk);
        if (progress)
            progress(readPosition);

        // Search up to the last complete line; the rest waits for the next chunk.
        qsizetype end = buffer.size();
        if (!atEnd) {
            const qsizetype newline = buffer.lastIndexOf('\n');
            if (newline >= 0)
                end = newline + 1;
            else if (buffer.size() < kMaxLine)
                continue; // a long line: read more
            else
                end = buffer.size() - length; // an over-long line: keep a tail for matches across the cut
        }
        if (end <= 0) {
            if (atEnd)
                return;
            continue;
        }

        const char *data = buffer.constData();
        qsizetype counted = 0;
        // The whole buffer is the haystack, so whole-word checks see the bytes after `end`.
        const QByteArrayView haystack(data, buffer.size());
        for (qsizetype index = pattern.indexIn(haystack, 0); index >= 0 && index < end;
             index = pattern.indexIn(haystack, index + length)) {
            const qint64 offset = bufferStart + index;
            if (offset >= to)
                return;
            if (offset < from)
                continue;
            line += countNewlines(data + counted, data + index);
            counted = index;
            if (!onMatch({offset, length, line, {}}))
                return;
        }
        if (atEnd)
            return;
        line += countNewlines(data + counted, data + end);
        buffer.remove(0, end);
        bufferStart += end;
    }
}

} // namespace

qint64 lineStart(const PieceTable &text, qint64 offset)
{
    qint64 end = std::clamp<qint64>(offset, 0, text.size());
    while (end > 0) {
        const qint64 begin = std::max<qint64>(0, end - kBackwardStep);
        const QByteArray chunk = text.read(begin, end - begin);
        const qsizetype newline = chunk.lastIndexOf('\n');
        if (newline >= 0)
            return begin + newline + 1;
        if (offset - begin >= kMaxLine) // over-long line: start searching here
            return begin;
        end = begin;
    }
    return 0;
}

void forEachMatch(const PieceTable &text, const SearchPattern &pattern, qint64 from, qint64 to,
                  const MatchCallback &onMatch, qint64 firstLine, std::stop_token stop,
                  const std::function<void(qint64)> &progress)
{
    from = std::clamp<qint64>(from, 0, text.size());
    to = std::clamp<qint64>(to, from, text.size());
    if (from >= to)
        return;
    if (pattern.spansLines())
        return forEachSpanningMatch(text, pattern, from, to, onMatch, firstLine, stop, progress);
    if (pattern.isLiteral())
        return forEachLiteralMatch(text, pattern, from, to, onMatch, firstLine, stop, progress);

    qint64 line = firstLine;
    qint64 readPosition = lineStart(text, from);
    qint64 bufferStart = readPosition;
    QByteArray buffer;
    qsizetype lineBegin = 0;
    bool keepGoing = true;

    // Matches one line that starts at document offset `lineOffset`.
    const auto searchLine = [&](qint64 lineOffset, QByteArrayView bytes) {
        return pattern.matchLine(bytes, [&](const SearchPattern::LineMatch &match) {
            const qint64 offset = lineOffset + match.start;
            if (offset < from)
                return true;
            if (offset >= to)
                return keepGoing = false;
            return keepGoing = onMatch({offset, match.length, line, match.captures});
        });
    };

    while (keepGoing && !stop.stop_requested()) {
        const qsizetype newline = buffer.indexOf('\n', lineBegin);
        if (newline < 0) {
            const bool tooLong = buffer.size() - lineBegin >= kMaxLine;
            if (!tooLong && readPosition < text.size()) {
                buffer.remove(0, lineBegin);
                bufferStart += lineBegin;
                lineBegin = 0;
                const QByteArray chunk = text.read(readPosition, kChunk);
                if (!chunk.isEmpty()) {
                    buffer.append(chunk);
                    readPosition += chunk.size();
                    if (progress)
                        progress(readPosition);
                    continue;
                }
            }
            // The last line, or a piece of an over-long one.
            const qint64 lineOffset = bufferStart + lineBegin;
            if (lineOffset < to && lineBegin < buffer.size())
                searchLine(lineOffset, QByteArrayView(buffer).sliced(lineBegin));
            if (!tooLong || readPosition >= text.size())
                return;
            lineBegin = buffer.size();
            continue;
        }

        const qint64 lineOffset = bufferStart + lineBegin;
        if (lineOffset >= to)
            return;
        qsizetype end = newline;
        if (end > lineBegin && buffer.at(end - 1) == '\r')
            --end;
        searchLine(lineOffset, QByteArrayView(buffer).sliced(lineBegin, end - lineBegin));
        lineBegin = newline + 1;
        ++line;
    }
}

std::optional<SearchMatch> findNext(const PieceTable &text, const SearchPattern &pattern, qint64 from, bool forward,
                                    bool wrapAround, bool *wrapped, std::stop_token stop)
{
    if (wrapped)
        *wrapped = false;
    std::optional<SearchMatch> found;
    const auto first = [&](const SearchMatch &match) {
        found = match;
        return false;
    };
    const auto last = [&](const SearchMatch &match) {
        found = match;
        return true;
    };

    if (forward) {
        forEachMatch(text, pattern, from, text.size(), first, 0, stop);
        if (!found && wrapAround) {
            forEachMatch(text, pattern, 0, from, first, 0, stop);
            if (wrapped)
                *wrapped = found.has_value();
        }
        return found;
    }

    // Backward: look at growing windows before `from`, nearest first.
    qint64 end = std::clamp<qint64>(from, 0, text.size());
    for (qint64 window = kBackwardStep; end > 0 && !found && !stop.stop_requested(); window *= 4) {
        const qint64 begin = std::max<qint64>(0, end - window);
        forEachMatch(text, pattern, begin, end, last, 0, stop);
        end = begin;
    }
    if (!found && wrapAround) {
        forEachMatch(text, pattern, from, text.size(), last, 0, stop);
        if (wrapped)
            *wrapped = found.has_value();
    }
    return found;
}

} // namespace wplus::TextSearch
