#include "LogStatistics.h"

#include <algorithm>

namespace wplus {

namespace {

constexpr qsizetype kMessageBytes = 512; // of an entry's first line
constexpr int kMaxWords = 64;
constexpr int kMaxCompared = 64;         // groups of a bucket compared with a new entry
const QByteArray kAny = QByteArrayLiteral("<*>");

bool isDigit(char c) { return c >= '0' && c <= '9'; }
bool isHex(char c) { return isDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
bool isAlpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool isEdge(char c)
{
    return c == '[' || c == ']' || c == '(' || c == ')' || c == '{' || c == '}' || c == '<' || c == '>' || c == ','
           || c == ';' || c == '"' || c == '\'' || c == '=' || c == ':';
}

bool isIpv4(QByteArrayView t)
{
    int dots = 0;
    int digits = 0;
    qsizetype i = 0;
    for (; i < t.size() && t[i] != ':'; ++i) {
        if (t[i] == '.') {
            if (digits == 0)
                return false;
            ++dots;
            digits = 0;
        } else if (isDigit(t[i]) && digits < 3) {
            ++digits;
        } else {
            return false;
        }
    }
    if (dots != 3 || digits == 0)
        return false;
    for (++i; i < t.size(); ++i) // :port
        if (!isDigit(t[i]))
            return false;
    return true;
}

bool isGuid(QByteArrayView t)
{
    if (t.size() != 36)
        return false;
    for (qsizetype i = 0; i < 36; ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23 ? t[i] != '-' : !isHex(t[i]))
            return false;
    }
    return true;
}

// One word without its brackets and quotes, appended to `out`: the variable kind, or the word.
void maskCore(QByteArrayView t, QByteArray &out)
{
    bool digit = false;
    for (const char c : t)
        digit = digit || isDigit(c);
    if (!digit) {
        out.append(t);
        return;
    }
    if (isIpv4(t)) {
        out.append("<IP>");
        return;
    }
    if (isGuid(t)) {
        out.append("<ID>");
        return;
    }
    if (t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X')) {
        out.append("<HEX>");
        return;
    }
    bool number = true;
    bool hex = true;
    int colons = 0;
    for (const char c : t) {
        number = number && (isDigit(c) || c == '.' || c == ':' || c == ',' || c == '-' || c == '/' || c == '+' || c == '_');
        hex = hex && (isHex(c) || c == '-' || c == ':');
        colons += c == ':' ? 1 : 0;
    }
    if (number) {
        out.append("<N>");
        return;
    }
    if (hex && colons >= 2) {
        out.append("<IP>"); // IPv6
        return;
    }
    if (hex && t.size() >= 6) {
        out.append("<ID>"); // hashes, request ids
        return;
    }
    // An error code like AH00037, E1117, ORA-00942 stays: it names the error.
    qsizetype letters = 0;
    while (letters < t.size() && (isAlpha(t[letters]) || t[letters] == '-'))
        ++letters;
    bool codeDigits = letters >= 1 && t.size() - letters <= 6;
    for (qsizetype i = letters; i < t.size() && codeDigits; ++i)
        codeDigits = isDigit(t[i]);
    if (codeDigits) {
        out.append(t);
        return;
    }
    // Otherwise digit runs inside the word: pid1234 -> pid<N>
    for (qsizetype i = 0; i < t.size();) {
        if (isDigit(t[i])) {
            while (i < t.size() && (isDigit(t[i]) || ((t[i] == '.' || t[i] == ',') && i + 1 < t.size() && isDigit(t[i + 1]))))
                ++i;
            out.append("<N>");
        } else {
            out.append(t[i++]);
        }
    }
}

void maskWord(QByteArrayView word, QByteArray &out)
{
    qsizetype start = 0;
    qsizetype end = word.size();
    while (start < end && isEdge(word[start]))
        ++start;
    while (end > start && (isEdge(word[end - 1]) || word[end - 1] == '.'))
        --end;
    out.append(word.first(start));
    // key=value: the value alone
    if (const qsizetype equals = word.sliced(start, end - start).indexOf('='); equals > 0) {
        out.append(word.sliced(start, equals + 1));
        maskCore(word.sliced(start + equals + 1, end - start - equals - 1), out);
    } else {
        maskCore(word.sliced(start, end - start), out);
    }
    out.append(word.sliced(end));
}

// The masked words of a line into `buffer`, their ranges into `spans` (both reused).
void maskLine(QByteArrayView line, const std::vector<QRegularExpression> &variableParts, QByteArray &buffer,
              std::vector<std::pair<int, int>> &spans)
{
    buffer.clear();
    spans.clear();
    const LogLevelMatch stamp = detectLogTimestamp(line); // without the time stamp at the start
    if (stamp.length > 0 && stamp.start <= 1) {
        qsizetype from = stamp.start + stamp.length;
        if (stamp.start == 1 && from < line.size() && line[from] == ']')
            ++from;
        line = line.sliced(from);
    }
    line = line.first(std::min(line.size(), kMessageBytes));
    QByteArray replaced;
    if (!variableParts.empty()) { // the user's expressions on the decoded text
        QString decoded = QString::fromUtf8(line);
        for (const QRegularExpression &expression : variableParts)
            decoded.replace(expression, QStringLiteral("<*>"));
        replaced = decoded.toUtf8();
        line = replaced;
    }
    for (qsizetype i = 0; i < line.size() && int(spans.size()) < kMaxWords;) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t'))
            ++i;
        qsizetype end = i;
        while (end < line.size() && line[end] != ' ' && line[end] != '\t')
            ++end;
        if (end > i) {
            const int from = int(buffer.size());
            maskWord(line.sliced(i, end - i), buffer);
            spans.emplace_back(from, int(buffer.size()) - from);
        }
        i = end;
    }
}

} // namespace

LogStatistics::LogStatistics()
    : LogStatistics(Options())
{
}

LogStatistics::LogStatistics(Options options)
    : m_options(std::move(options))
{
}

std::vector<QByteArray> LogStatistics::maskedWords(QByteArrayView line, const std::vector<QRegularExpression> &variableParts)
{
    QByteArray buffer;
    std::vector<std::pair<int, int>> spans;
    maskLine(line, variableParts, buffer, spans);
    std::vector<QByteArray> words;
    for (const auto &[from, length] : spans)
        words.push_back(buffer.mid(from, length));
    return words;
}

void LogStatistics::add(QByteArrayView line, LogLevel level, qint64 offset, qint64 lineNumber)
{
    maskLine(line, m_options.variableParts, m_buffer, m_spans);
    const auto word = [this](size_t w) {
        return QByteArrayView(m_buffer).sliced(m_spans[w].first, m_spans[w].second);
    };
    const size_t n = m_spans.size();
    m_key.clear();
    m_key += char('0' + int(level));
    m_key += QByteArray::number(qulonglong(n));
    m_key += '|';
    if (n > 0 && !word(0).contains('<'))
        m_key += word(0);

    int found = -1;
    auto bucketIt = m_buckets.find(m_key);
    if (bucketIt == m_buckets.end())
        bucketIt = m_buckets.insert(m_key, {});
    std::vector<int> &bucket = bucketIt.value();
    for (int i = int(bucket.size()) - 1, compared = 0; i >= 0 && compared < kMaxCompared && found < 0; --i, ++compared) {
        const std::vector<QByteArray> &pattern = m_words[size_t(bucket[size_t(i)])];
        size_t same = 0;
        size_t sameFixed = 0; // equal words that are not variable
        for (size_t w = 0; w < n; ++w) {
            if (pattern[w] == word(w) || pattern[w] == kAny) {
                ++same;
                sameFixed += pattern[w] == kAny || word(w).startsWith('<') ? 0 : 1;
            }
        }
        if (n == 0 || (same * 2 >= n && sameFixed > 0) || same == n)
            found = bucket[size_t(i)];
    }
    if (found < 0) {
        if (m_groups.size() >= m_options.maxGroups) {
            if (m_other < 0) {
                m_other = int(m_groups.size());
                m_groups.push_back({});
                m_words.push_back({});
            }
            found = m_other;
        } else {
            found = int(m_groups.size());
            Group group;
            group.level = level;
            m_groups.push_back(std::move(group));
            std::vector<QByteArray> words;
            words.reserve(n);
            QByteArray pattern;
            for (size_t w = 0; w < n; ++w) {
                words.push_back(word(w).toByteArray());
                if (w > 0)
                    pattern += ' ';
                pattern += word(w);
            }
            m_words.push_back(std::move(words));
            bucket.push_back(found);
            m_groups.back().pattern = pattern.isEmpty() ? QByteArrayLiteral("<*>") : pattern;
        }
    } else if (found != m_other) {
        // Words that differ become <*>.
        std::vector<QByteArray> &pattern = m_words[size_t(found)];
        bool changed = false;
        for (size_t w = 0; w < n; ++w) {
            if (pattern[w] != word(w) && pattern[w] != kAny) {
                pattern[w] = kAny;
                changed = true;
            }
        }
        if (changed) {
            QByteArray joined;
            for (const QByteArray &word : pattern)
                joined += (joined.isEmpty() ? QByteArray() : QByteArrayLiteral(" ")) + word;
            m_groups[size_t(found)].pattern = joined;
        }
    }
    Group &group = m_groups[size_t(found)];
    if (group.count == 0) {
        group.firstOffset = offset;
        group.firstLine = lineNumber;
    }
    ++group.count;
    group.lastOffset = offset;
    group.lastLine = lineNumber;
    if (m_storedOccurrences < m_options.maxOccurrences) {
        group.offsets.push_back(offset);
        group.lines.push_back(lineNumber);
        ++m_storedOccurrences;
    }
}

} // namespace wplus
