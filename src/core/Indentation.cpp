#include "Indentation.h"

#include "core/ProjectRoot.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

#include <array>
#include <cstring>

namespace wplus {

std::optional<Indentation> detectIndentation(QByteArrayView text)
{
    constexpr int kMaxLines = 20000;
    int tabLines = 0;
    int spaceLines = 0;
    int smallest = 0;
    std::array<int, 9> steps{}; // how often neighbouring lines differ by 2..8 spaces
    int previous = 0;           // spaces of the previous line with text, -1: it started with a tab
    const char *data = text.data();
    qsizetype start = 0;
    for (int lines = 0; start < text.size() && lines < kMaxLines; ++lines) {
        const void *found = std::memchr(data + start, '\n', size_t(text.size() - start));
        const qsizetype end = found ? static_cast<const char *>(found) - data : text.size();
        const QByteArrayView line = text.sliced(start, end - start);
        start = end + 1;
        qsizetype spaces = 0;
        while (spaces < line.size() && line[spaces] == ' ')
            ++spaces;
        qsizetype content = spaces;
        while (content < line.size() && (line[content] == ' ' || line[content] == '\t' || line[content] == '\r'))
            ++content;
        if (content == line.size())
            continue; // blank lines say nothing
        if (line[0] == '\t') {
            ++tabLines;
            previous = -1;
            continue;
        }
        if (line[spaces] == '\t') { // spaces, then a tab: no clear step
            previous = -1;
            continue;
        }
        if (spaces > 0 && line[spaces] == '*')
            continue; // " * text" continues a block comment, one space in
        if (spaces > 0) {
            ++spaceLines;
            if (smallest == 0 || spaces < smallest)
                smallest = int(spaces);
        }
        if (previous >= 0) {
            const qsizetype step = spaces > previous ? spaces - previous : previous - spaces;
            if (step >= 2 && step <= 8)
                ++steps[size_t(step)];
        }
        previous = int(spaces);
    }
    if (tabLines == 0 && spaceLines == 0)
        return std::nullopt;
    if (tabLines > spaceLines)
        return Indentation{true, 0};
    int best = 0;
    for (int step = 2; step <= 8; ++step) {
        if (steps[size_t(step)] > steps[size_t(best)])
            best = step; // a tie keeps the smaller step
    }
    return Indentation{false, best > 0 ? best : smallest};
}

namespace EditorConfig {

File parse(QByteArrayView text)
{
    File file;
    Section *section = nullptr;
    const QList<QByteArray> lines = text.toByteArray().split('\n');
    for (const QByteArray &raw : lines) {
        const QString line = QString::fromUtf8(raw).trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')) || line.startsWith(QLatin1Char(';')))
            continue;
        if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']'))) {
            file.sections.append(Section{line.mid(1, line.size() - 2), {}});
            section = &file.sections.last();
            continue;
        }
        const qsizetype equals = line.indexOf(QLatin1Char('='));
        if (equals <= 0)
            continue;
        const QString key = line.left(equals).trimmed().toLower();
        const QString value = line.mid(equals + 1).trimmed();
        if (!section) {
            if (key == QLatin1String("root"))
                file.root = value.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0;
            continue;
        }
        section->properties.append({key, value});
    }
    return file;
}

namespace {

// The matching '}' of the '{' at `open`, -1 if there is none.
qsizetype closingBrace(const QString &pattern, qsizetype open)
{
    int depth = 0;
    for (qsizetype i = open; i < pattern.size(); ++i) {
        if (pattern[i] == QLatin1Char('\\')) {
            ++i;
        } else if (pattern[i] == QLatin1Char('{')) {
            ++depth;
        } else if (pattern[i] == QLatin1Char('}') && --depth == 0) {
            return i;
        }
    }
    return -1;
}

// The glob as a regular expression; numeric ranges become capture groups, in `ranges`.
QString toRegex(const QString &glob, QList<std::pair<qint64, qint64>> &ranges)
{
    static const QRegularExpression range(QStringLiteral(R"(^([+-]?\d+)\.\.([+-]?\d+)$)"));
    QString out;
    for (qsizetype i = 0; i < glob.size(); ++i) {
        const QChar c = glob[i];
        if (c == QLatin1Char('\\') && i + 1 < glob.size()) {
            out += QRegularExpression::escape(QString(glob[++i]));
        } else if (c == QLatin1Char('*')) {
            if (i + 1 < glob.size() && glob[i + 1] == QLatin1Char('*')) {
                ++i;
                if (i + 1 < glob.size() && glob[i + 1] == QLatin1Char('/')) {
                    ++i;
                    out += QStringLiteral("(?:.*/)?"); // "**/" also matches no folder
                } else {
                    out += QStringLiteral(".*");
                }
            } else {
                out += QStringLiteral("[^/]*");
            }
        } else if (c == QLatin1Char('?')) {
            out += QStringLiteral("[^/]");
        } else if (c == QLatin1Char('[')) {
            const qsizetype close = glob.indexOf(QLatin1Char(']'), i + 1);
            if (close < 0 || glob.mid(i, close - i).contains(QLatin1Char('/'))) {
                out += QStringLiteral("\\[");
                continue;
            }
            QString set = glob.mid(i + 1, close - i - 1);
            const bool negated = set.startsWith(QLatin1Char('!'));
            if (negated)
                set.remove(0, 1);
            set.replace(QLatin1Char('\\'), QStringLiteral("\\\\")).replace(QLatin1Char('['), QStringLiteral("\\["));
            if (set.startsWith(QLatin1Char('^')))
                set.prepend(QLatin1Char('\\')); // a literal ^, not a negation
            out += (negated ? QStringLiteral("[^") : QStringLiteral("[")) + set + QLatin1Char(']');
            i = close;
        } else if (c == QLatin1Char('{')) {
            const qsizetype close = closingBrace(glob, i);
            if (close < 0) {
                out += QStringLiteral("\\{");
                continue;
            }
            const QString inner = glob.mid(i + 1, close - i - 1);
            i = close;
            if (const QRegularExpressionMatch match = range.match(inner); match.hasMatch()) {
                const qint64 a = match.captured(1).toLongLong();
                const qint64 b = match.captured(2).toLongLong();
                ranges.append({std::min(a, b), std::max(a, b)});
                out += QStringLiteral("([+-]?\\d+)");
                continue;
            }
            // Alternatives at the top level of the braces.
            QStringList parts;
            int depth = 0;
            qsizetype from = 0;
            for (qsizetype k = 0; k < inner.size(); ++k) {
                if (inner[k] == QLatin1Char('\\'))
                    ++k;
                else if (inner[k] == QLatin1Char('{'))
                    ++depth;
                else if (inner[k] == QLatin1Char('}'))
                    --depth;
                else if (inner[k] == QLatin1Char(',') && depth == 0) {
                    parts << inner.mid(from, k - from);
                    from = k + 1;
                }
            }
            parts << inner.mid(from);
            if (parts.size() == 1) { // "{word}" is literal
                out += QStringLiteral("\\{") + toRegex(inner, ranges) + QStringLiteral("\\}");
                continue;
            }
            QStringList alternatives;
            for (const QString &part : parts)
                alternatives << toRegex(part, ranges);
            out += QStringLiteral("(?:") + alternatives.join(QLatin1Char('|')) + QLatin1Char(')');
        } else {
            out += QRegularExpression::escape(QString(c));
        }
    }
    return out;
}

} // namespace

bool matches(const QString &pattern, const QString &path)
{
    QString glob = pattern;
    if (!glob.contains(QLatin1Char('/')))
        glob.prepend(QStringLiteral("**/"));
    else if (glob.startsWith(QLatin1Char('/')))
        glob.remove(0, 1);
    QList<std::pair<qint64, qint64>> ranges;
    const QRegularExpression regex(QLatin1Char('^') + toRegex(glob, ranges) + QLatin1Char('$'));
    const QRegularExpressionMatch match = regex.match(path);
    if (!match.hasMatch())
        return false;
    for (qsizetype i = 0; i < ranges.size(); ++i) {
        const qint64 number = match.captured(int(i) + 1).toLongLong();
        if (number < ranges[i].first || number > ranges[i].second)
            return false;
    }
    return true;
}

QHash<QString, QString> propertiesFor(const QString &filePath)
{
    QHash<QString, QString> properties;
    if (filePath.isEmpty())
        return properties;
    constexpr qint64 kMaxFileSize = 1024 * 1024;
    // From the file's folder upward; applied from the outermost to the nearest.
    QList<std::pair<QString, File>> files;
    walkUpwards(QFileInfo(filePath).absoluteFilePath(), [&files](const QDir &dir) {
        QFile config(dir.filePath(QStringLiteral(".editorconfig")));
        if (config.size() <= kMaxFileSize && config.open(QIODevice::ReadOnly)) {
            File file = parse(config.readAll());
            const bool root = file.root;
            files.prepend({dir.absolutePath(), std::move(file)});
            return root;
        }
        return false;
    });
    const QString absolute = QFileInfo(filePath).absoluteFilePath();
    for (const auto &[folder, file] : std::as_const(files)) {
        const QString relative = QDir(folder).relativeFilePath(absolute);
        for (const Section &section : file.sections) {
            if (!matches(section.pattern, relative))
                continue;
            for (const auto &[key, value] : section.properties) {
                if (value.compare(QLatin1String("unset"), Qt::CaseInsensitive) == 0)
                    properties.remove(key);
                else
                    properties.insert(key, value.toLower());
            }
        }
    }
    return properties;
}

Settings settingsFrom(const QHash<QString, QString> &properties)
{
    Settings settings;
    const QString style = properties.value(QStringLiteral("indent_style"));
    if (style == QLatin1String("tab"))
        settings.indentTabs = true;
    else if (style == QLatin1String("space"))
        settings.indentTabs = false;
    bool ok = false;
    const QString indentSize = properties.value(QStringLiteral("indent_size"));
    const int size = indentSize.toInt(&ok);
    const int tabWidth = properties.value(QStringLiteral("tab_width")).toInt();
    settings.tabWidth = tabWidth > 0 ? tabWidth : (ok && size > 0 ? size : 0);
    if (ok && size > 0)
        settings.indentSize = size;
    else if (indentSize == QLatin1String("tab"))
        settings.indentSize = settings.tabWidth;
    const QString eol = properties.value(QStringLiteral("end_of_line"));
    if (eol == QLatin1String("lf") || eol == QLatin1String("crlf") || eol == QLatin1String("cr"))
        settings.endOfLine = eol;
    settings.trimTrailingWhitespace = properties.value(QStringLiteral("trim_trailing_whitespace")) == QLatin1String("true");
    settings.insertFinalNewline = properties.value(QStringLiteral("insert_final_newline")) == QLatin1String("true");
    return settings;
}

} // namespace EditorConfig

} // namespace wplus
