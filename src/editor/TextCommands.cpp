#include "TextCommands.h"

#include <QSet>

#include <algorithm>
#include <limits>
#include <vector>

namespace wplus {

namespace {

struct Change
{
    qsizetype at = 0;      // in the original text
    qsizetype removed = 0; // bytes removed there
    QByteArray inserted;
};

struct Line
{
    qsizetype start = 0;
    qsizetype end = 0; // the end of the content (before "\r\n" or "\n")
};

std::vector<Line> splitLines(const QByteArray &text)
{
    std::vector<Line> lines;
    qsizetype start = 0;
    while (true) {
        const qsizetype newline = text.indexOf('\n', start);
        const qsizetype stop = newline < 0 ? text.size() : newline;
        const qsizetype end = stop > start && text[stop - 1] == '\r' ? stop - 1 : stop;
        lines.push_back({start, end});
        if (newline < 0)
            break;
        start = newline + 1;
    }
    return lines;
}

qsizetype indentOf(const QByteArray &text, const Line &line)
{
    qsizetype i = line.start;
    while (i < line.end && (text[i] == ' ' || text[i] == '\t'))
        ++i;
    return i - line.start;
}

bool isBlank(const QByteArray &text, const Line &line)
{
    return indentOf(text, line) == line.end - line.start;
}

// Where `offset` of the original text is after the changes (sorted by position). An insertion
// exactly at `offset` moves it, unless `stayBefore` (the start of a selection keeps the marker in).
qsizetype mapOffset(qsizetype offset, const std::vector<Change> &changes, bool stayBefore)
{
    qsizetype shift = 0;
    for (const Change &change : changes) {
        if (change.at > offset || (change.at == offset && stayBefore))
            break;
        if (offset >= change.at + change.removed) {
            shift += change.inserted.size() - change.removed;
            continue;
        }
        return change.at + shift + std::min<qsizetype>(offset - change.at, change.inserted.size());
    }
    return offset + shift;
}

std::optional<FormatEdit> apply(const FormatRequest &request, const QByteArray &text, std::vector<Change> changes)
{
    if (changes.empty())
        return std::nullopt;
    std::stable_sort(changes.begin(), changes.end(), [](const Change &a, const Change &b) { return a.at < b.at; });
    FormatEdit edit;
    qsizetype from = 0;
    for (const Change &change : changes) {
        edit.replacement += text.mid(from, change.at - from);
        edit.replacement += change.inserted;
        from = change.at + change.removed;
    }
    edit.replacement += text.mid(from);
    const bool selection = request.selectionEnd > request.selectionStart;
    edit.selectionStart = mapOffset(request.selectionStart, changes, selection);
    edit.selectionEnd = selection ? mapOffset(request.selectionEnd, changes, false) : edit.selectionStart;
    return edit;
}

} // namespace

std::optional<FormatEdit> commentLines(const FormatRequest &request, const CommentSyntax &syntax, CommentAction action)
{
    const QByteArray text = request.text.toByteArray();
    const QByteArray marker = syntax.line.toLatin1();
    const QByteArray open = syntax.blockStart.toLatin1();
    const QByteArray close = syntax.blockEnd.toLatin1();
    const bool hasBlock = !open.isEmpty() && !close.isEmpty();
    const std::vector<Line> lines = splitLines(text);

    if (action == CommentAction::Block) {
        if (!hasBlock)
            return marker.isEmpty() ? std::nullopt : commentLines(request, syntax, CommentAction::Add);
        qsizetype start = request.selectionStart;
        qsizetype end = request.selectionEnd;
        if (start == end) { // no selection: the caret's line, without its indentation
            const auto line = std::find_if(lines.begin(), lines.end(),
                                           [start](const Line &l) { return start >= l.start && start <= l.end; });
            if (line == lines.end() || isBlank(text, *line))
                return std::nullopt;
            start = line->start + indentOf(text, *line);
            end = line->end;
        }
        std::vector<Change> changes{{start, 0, open + ' '}, {end, 0, ' ' + close}};
        FormatRequest whole = request;
        whole.selectionStart = start;
        whole.selectionEnd = end;
        return apply(whole, text, std::move(changes));
    }

    if (action == CommentAction::RemoveBlock) {
        if (!hasBlock)
            return std::nullopt;
        const qsizetype start = text.lastIndexOf(open, request.selectionStart);
        if (start < 0)
            return std::nullopt;
        const qsizetype end = text.indexOf(close, start + open.size());
        if (end < 0 || end + close.size() < request.selectionEnd)
            return std::nullopt;
        const qsizetype frontSpace = start + open.size() < end && text[start + open.size()] == ' ' ? 1 : 0;
        const qsizetype backSpace = end - 1 >= start + open.size() + frontSpace && text[end - 1] == ' ' ? 1 : 0;
        return apply(request, text, {{start, open.size() + frontSpace, {}}, {end - backSpace, close.size() + backSpace, {}}});
    }

    // Line comments; a format with block comments only gets each line between the block markers.
    if (marker.isEmpty() && !hasBlock)
        return std::nullopt;
    std::vector<Line> targets;
    for (const Line &line : lines) {
        if (!isBlank(text, line))
            targets.push_back(line);
    }
    if (targets.empty())
        targets = lines;
    const auto content = [&](const Line &line) { return text.mid(line.start + indentOf(text, line), line.end - line.start - indentOf(text, line)); };
    const auto commented = [&](const Line &line) {
        const QByteArray body = content(line);
        return marker.isEmpty() ? body.startsWith(open) && body.endsWith(close) && body.size() >= open.size() + close.size()
                                : body.startsWith(marker);
    };
    if (action == CommentAction::Toggle)
        action = std::all_of(targets.begin(), targets.end(), commented) ? CommentAction::Remove : CommentAction::Add;

    std::vector<Change> changes;
    if (action == CommentAction::Add) {
        qsizetype indent = std::numeric_limits<qsizetype>::max();
        for (const Line &line : targets)
            indent = std::min(indent, indentOf(text, line));
        for (const Line &line : targets) {
            if (!marker.isEmpty()) {
                changes.push_back({line.start + indent, 0, marker + ' '});
            } else {
                changes.push_back({line.start + indentOf(text, line), 0, open + ' '});
                changes.push_back({line.end, 0, ' ' + close});
            }
        }
    } else { // Remove
        for (const Line &line : lines) {
            if (isBlank(text, line) || !commented(line))
                continue;
            const qsizetype at = line.start + indentOf(text, line);
            if (!marker.isEmpty()) {
                const qsizetype space = at + marker.size() < line.end && text[at + marker.size()] == ' ' ? 1 : 0;
                changes.push_back({at, marker.size() + space, {}});
            } else {
                const qsizetype frontSpace = at + open.size() < line.end - close.size() && text[at + open.size()] == ' ' ? 1 : 0;
                const qsizetype closeAt = line.end - close.size();
                const qsizetype backSpace = closeAt - 1 >= at + open.size() + frontSpace && text[closeAt - 1] == ' ' ? 1 : 0;
                changes.push_back({at, open.size() + frontSpace, {}});
                changes.push_back({closeAt - backSpace, close.size() + backSpace, {}});
            }
        }
    }
    return apply(request, text, std::move(changes));
}

// ---------------------------------------------------------------- line operations

namespace {

// The lines of a text: content and line ending ("" for the last line).
struct TextLines
{
    std::vector<QByteArray> contents;
    std::vector<QByteArray> endings;

    explicit TextLines(const QByteArray &text)
    {
        qsizetype start = 0;
        while (true) {
            const qsizetype newline = text.indexOf('\n', start);
            const qsizetype stop = newline < 0 ? text.size() : newline;
            const qsizetype end = stop > start && text[stop - 1] == '\r' ? stop - 1 : stop;
            contents.push_back(text.mid(start, end - start));
            endings.push_back(newline < 0 ? QByteArray() : text.mid(end, newline + 1 - end));
            if (newline < 0)
                break;
            start = newline + 1;
        }
    }
    qsizetype size() const { return qsizetype(contents.size()); }
    QByteArray joined() const
    {
        QByteArray result;
        for (qsizetype i = 0; i < size(); ++i)
            result += contents[i] + endings[i];
        return result;
    }
};

struct Spot
{
    qsizetype line = 0;
    qsizetype column = 0;
};

Spot spotOf(const TextLines &lines, qsizetype offset)
{
    qsizetype position = 0;
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const qsizetype length = lines.contents[i].size() + lines.endings[i].size();
        if (offset < position + length || i == lines.size() - 1)
            return {i, std::clamp<qsizetype>(offset - position, 0, lines.contents[i].size())};
        position += length;
    }
    return {};
}

qsizetype offsetOf(const TextLines &lines, Spot spot)
{
    qsizetype position = 0;
    const qsizetype line = std::clamp<qsizetype>(spot.line, 0, lines.size() - 1);
    for (qsizetype i = 0; i < line; ++i)
        position += lines.contents[i].size() + lines.endings[i].size();
    return position + std::clamp<qsizetype>(spot.column, 0, lines.contents[line].size());
}

bool isSpaceOrTab(char c)
{
    return c == ' ' || c == '\t';
}

QByteArray trimmedEnd(QByteArray text)
{
    qsizetype end = text.size();
    while (end > 0 && isSpaceOrTab(text[end - 1]))
        --end;
    text.truncate(end);
    return text;
}

// The block of lines the selection touches.
struct Block
{
    Spot from;
    Spot to;
    qsizetype first = 0;
    qsizetype last = 0;
};

Block blockOf(const FormatRequest &request, const TextLines &lines)
{
    Block block;
    block.from = spotOf(lines, request.selectionStart);
    block.to = spotOf(lines, request.selectionEnd);
    block.first = block.from.line;
    block.last = block.to.line;
    if (request.selectionEnd > request.selectionStart && block.to.column == 0 && block.last > block.first)
        --block.last; // whole lines: the line where the selection ends is not part of it
    return block;
}

FormatEdit editOf(const TextLines &lines, Spot from, Spot to)
{
    FormatEdit edit;
    edit.replacement = lines.joined();
    edit.selectionStart = offsetOf(lines, from);
    edit.selectionEnd = offsetOf(lines, to);
    return edit;
}

// The whole block selected, up to the end of its last line.
FormatEdit blockSelected(const TextLines &lines, qsizetype first, qsizetype last)
{
    return editOf(lines, {first, 0}, {last, lines.contents[std::min(last, lines.size() - 1)].size()});
}

} // namespace

std::optional<FormatEdit> editLineBlock(const FormatRequest &request, LineAction action)
{
    const QByteArray text = request.text.toByteArray();
    TextLines lines(text);
    Block block = blockOf(request, lines);
    const qsizetype first = block.first;
    qsizetype last = block.last;
    const qsizetype count = last - first + 1;
    switch (action) {
    case LineAction::Duplicate: {
        TextLines result = lines;
        if (result.endings[last].isEmpty())
            result.endings[last] = request.lineEnding.toByteArray();
        for (qsizetype i = 0; i < count; ++i) {
            result.contents.insert(result.contents.begin() + last + 1 + i, lines.contents[first + i]);
            result.endings.insert(result.endings.begin() + last + 1 + i, lines.endings[first + i]);
        }
        return editOf(result, {block.from.line + count, block.from.column}, {block.to.line + count, block.to.column});
    }
    case LineAction::MoveUp:
    case LineAction::MoveDown: {
        const bool up = action == LineAction::MoveUp;
        if (up ? first == 0 : last + 1 >= lines.size())
            return std::nullopt;
        TextLines result = lines;
        // The contents rotate; the endings stay where they are.
        if (up)
            std::rotate(result.contents.begin() + first - 1, result.contents.begin() + first, result.contents.begin() + last + 1);
        else
            std::rotate(result.contents.begin() + first, result.contents.begin() + last + 1, result.contents.begin() + last + 2);
        const qsizetype delta = up ? -1 : 1;
        return editOf(result, {block.from.line + delta, block.from.column}, {block.to.line + delta, block.to.column});
    }
    case LineAction::Join: {
        if (first == last) {
            if (last + 1 >= lines.size())
                return std::nullopt;
            ++last;
        }
        QByteArray joined = lines.contents[first];
        qsizetype joinPoint = -1;
        for (qsizetype i = first + 1; i <= last; ++i) {
            QByteArray next = lines.contents[i];
            qsizetype skip = 0;
            while (skip < next.size() && isSpaceOrTab(next[skip]))
                ++skip;
            next.remove(0, skip);
            joined = trimmedEnd(joined);
            if (joinPoint < 0)
                joinPoint = joined.size();
            if (!joined.isEmpty() && !next.isEmpty())
                joined += ' ';
            joined += next;
        }
        TextLines result = lines;
        result.contents[first] = joined;
        result.endings[first] = lines.endings[last];
        result.contents.erase(result.contents.begin() + first + 1, result.contents.begin() + last + 1);
        result.endings.erase(result.endings.begin() + first + 1, result.endings.begin() + last + 1);
        if (request.selectionStart == request.selectionEnd)
            return editOf(result, {first, joinPoint}, {first, joinPoint});
        return blockSelected(result, first, first);
    }
    case LineAction::RemoveDuplicates: {
        TextLines result = lines;
        result.contents.erase(result.contents.begin() + first, result.contents.begin() + last + 1);
        result.endings.erase(result.endings.begin() + first, result.endings.begin() + last + 1);
        std::vector<QByteArray> kept;
        QSet<QByteArray> seen;
        for (qsizetype i = first; i <= last; ++i) {
            if (!seen.contains(lines.contents[i])) {
                seen.insert(lines.contents[i]);
                kept.push_back(lines.contents[i]);
            }
        }
        if (qsizetype(kept.size()) == count)
            return std::nullopt;
        for (qsizetype j = 0; j < qsizetype(kept.size()); ++j) {
            // Endings by position; the last kept line ends like the block did.
            const QByteArray &ending = j + 1 == qsizetype(kept.size()) ? lines.endings[last] : lines.endings[first + j];
            result.contents.insert(result.contents.begin() + first + j, kept[j]);
            result.endings.insert(result.endings.begin() + first + j, ending);
        }
        return blockSelected(result, first, first + qsizetype(kept.size()) - 1);
    }
    case LineAction::TrimTrailing: {
        TextLines result = lines;
        bool changed = false;
        for (qsizetype i = first; i <= last; ++i) {
            result.contents[i] = trimmedEnd(lines.contents[i]);
            changed = changed || result.contents[i].size() != lines.contents[i].size();
        }
        if (!changed)
            return std::nullopt;
        return editOf(result, block.from, block.to); // columns past the new ends are clamped
    }
    case LineAction::Reverse: {
        if (count < 2)
            return std::nullopt;
        TextLines result = lines;
        std::reverse(result.contents.begin() + first, result.contents.begin() + last + 1);
        if (result.contents == lines.contents)
            return std::nullopt;
        return blockSelected(result, first, last);
    }
    }
    return std::nullopt;
}

std::optional<FormatEdit> shiftLines(const FormatRequest &request, QByteArrayView unit, int tabWidth, bool outdent)
{
    const QByteArray text = request.text.toByteArray();
    TextLines lines(text);
    const Block block = blockOf(request, lines);
    const qsizetype spaces = unit == QByteArrayView("\t") ? std::max(1, tabWidth) : std::max<qsizetype>(1, unit.size());
    TextLines result = lines;
    std::vector<qsizetype> shift(size_t(lines.size()), 0); // bytes added (+) or removed (-) at each line's start
    bool changed = false;
    for (qsizetype i = block.first; i <= block.last; ++i) {
        QByteArray &line = result.contents[i];
        if (!outdent) {
            if (line.isEmpty())
                continue;
            line.prepend(unit.toByteArray());
            shift[size_t(i)] = unit.size();
        } else {
            qsizetype remove = 0;
            if (!line.isEmpty() && line[0] == '\t')
                remove = 1;
            else
                while (remove < spaces && remove < line.size() && line[remove] == ' ')
                    ++remove;
            if (remove > 0 && remove < line.size() && line[remove] == '\t' && remove < spaces)
                ++remove; // spaces before a tab: that tab is the rest of the level
            line.remove(0, remove);
            shift[size_t(i)] = -remove;
        }
        changed = changed || shift[size_t(i)] != 0;
    }
    if (!changed)
        return std::nullopt;
    if (block.last > block.first)
        return blockSelected(result, block.first, block.last);
    const auto moved = [&](Spot spot) {
        spot.column = std::clamp<qsizetype>(spot.column + shift[size_t(spot.line)], 0, result.contents[spot.line].size());
        return spot;
    };
    return editOf(result, moved(block.from), moved(block.to));
}

std::optional<FormatEdit> convertTabs(const FormatRequest &request, TabConversion conversion, int tabWidth, bool utf8)
{
    const qsizetype width = std::max(1, tabWidth);
    const QByteArray text = request.text.toByteArray();
    TextLines lines(text);
    const Block block = blockOf(request, lines);
    const auto nextStop = [width](qsizetype column) { return (column / width + 1) * width; };
    TextLines result = lines;
    for (qsizetype i = block.first; i <= block.last; ++i) {
        const QByteArray &line = lines.contents[i];
        QByteArray converted;
        qsizetype column = 0;
        qsizetype at = 0;
        // The indentation and its width in columns.
        while (at < line.size() && isSpaceOrTab(line[at])) {
            column = line[at] == '\t' ? nextStop(column) : column + 1;
            ++at;
        }
        const QByteArray indentation = line.left(at);
        switch (conversion) {
        case TabConversion::LeadingTabsToSpaces:
            converted = indentation.contains('\t') ? QByteArray(column, ' ') + line.mid(at) : line;
            break;
        case TabConversion::LeadingSpacesToTabs:
            converted = QByteArray(column / width, '\t') + QByteArray(column % width, ' ') + line.mid(at);
            break;
        case TabConversion::AllTabsToSpaces:
            column = 0;
            for (const char c : line) {
                if (c == '\t') {
                    const qsizetype stop = nextStop(column);
                    converted += QByteArray(stop - column, ' ');
                    column = stop;
                } else {
                    converted += c;
                    if (!utf8 || (uchar(c) & 0xC0) != 0x80)
                        ++column;
                }
            }
            break;
        }
        result.contents[i] = converted;
    }
    if (result.contents == lines.contents)
        return std::nullopt;
    if (request.selectionStart != request.selectionEnd)
        return blockSelected(result, block.first, block.last);
    // The caret keeps its place in the text after the changed indentation.
    const qsizetype line = block.from.line;
    const qsizetype distance = lines.contents[line].size() - block.from.column;
    const qsizetype column = std::max<qsizetype>(0, result.contents[line].size() - distance);
    return editOf(result, {line, column}, {line, column});
}

std::optional<FormatEdit> sortLines(const FormatRequest &request,
                                    const std::function<bool(QByteArrayView, QByteArrayView)> &less)
{
    const QByteArray text = request.text.toByteArray();
    TextLines lines(text);
    const Block block = blockOf(request, lines);
    if (block.last <= block.first)
        return std::nullopt;
    TextLines result = lines;
    std::stable_sort(result.contents.begin() + block.first, result.contents.begin() + block.last + 1,
                     [&less](const QByteArray &a, const QByteArray &b) { return less(a, b); });
    if (result.contents == lines.contents)
        return std::nullopt;
    return blockSelected(result, block.first, block.last);
}

} // namespace wplus
