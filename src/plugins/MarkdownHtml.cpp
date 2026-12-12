#include "MarkdownHtml.h"

#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>

#include <algorithm>

namespace wplus {

namespace {

QString escape(QStringView text)
{
    QString out;
    out.reserve(text.size() + 16);
    for (const QChar c : text) {
        switch (c.unicode()) {
        case '&': out += QLatin1String("&amp;"); break;
        case '<': out += QLatin1String("&lt;"); break;
        case '>': out += QLatin1String("&gt;"); break;
        case '"': out += QLatin1String("&quot;"); break;
        default: out += c;
        }
    }
    return out;
}

// An attribute value: escaped, but entities written in the source stay.
QString attribute(const QString &text)
{
    return escape(text).replace(QLatin1String("&amp;amp;"), QLatin1String("&amp;"));
}

// A link or image address for the page: addresses that run code when clicked (javascript:,
// vbscript:, data: other than pictures) become "#". Browsers ignore control characters and
// spaces inside the scheme ("java\tscript:"), so they are left out before comparing.
QString safeUrl(const QString &url)
{
    QString scheme;
    for (const QChar c : url) {
        if (c == QLatin1Char(':'))
            break;
        if (c.unicode() > 0x20)
            scheme += c.toLower();
    }
    if (scheme == QLatin1String("javascript") || scheme == QLatin1String("vbscript"))
        return QStringLiteral("#");
    if (scheme == QLatin1String("data") && !url.simplified().remove(QLatin1Char(' ')).startsWith(QLatin1String("data:image/"), Qt::CaseInsensitive))
        return QStringLiteral("#");
    return url;
}

// GFM's "disallowed raw HTML": these tags are written as text (their '<' as &lt;).
QString filterTags(const QString &html)
{
    static const QRegularExpression disallowed(
        QStringLiteral(R"(<(?=\s*/?\s*(title|textarea|style|xmp|iframe|noembed|noframes|script|plaintext)\b))"),
        QRegularExpression::CaseInsensitiveOption);
    QString out = html;
    return out.replace(disallowed, QStringLiteral("&lt;"));
}

int indentOf(QStringView line)
{
    int n = 0;
    for (const QChar c : line) {
        if (c == QLatin1Char(' '))
            ++n;
        else if (c == QLatin1Char('\t'))
            n += 4 - n % 4;
        else
            break;
    }
    return n;
}

QString stripIndent(const QString &line, int count)
{
    int removed = 0;
    int i = 0;
    while (i < line.size() && removed < count) {
        if (line[i] == QLatin1Char(' '))
            ++removed;
        else if (line[i] == QLatin1Char('\t'))
            removed += 4 - removed % 4;
        else
            break;
        ++i;
    }
    return line.mid(i);
}

// The line without its first `count` columns, whatever they are (a list marker and its blanks).
QString dropColumns(const QString &line, int count)
{
    int column = 0;
    int i = 0;
    while (i < line.size() && column < count) {
        column += line[i] == QLatin1Char('\t') ? 4 - column % 4 : 1;
        ++i;
    }
    return line.mid(i);
}

bool blank(const QString &line)
{
    return line.trimmed().isEmpty();
}

struct Heading
{
    int level;
    QString id;
    QString text; // plain
};

struct Footnote
{
    QString id;
    QStringList lines;
};

class Converter
{
public:
    Converter(const HtmlExportRequest &request)
        : m_request(request)
    {
    }

    HtmlExport run(const QString &text)
    {
        QStringList lines = text.split(QLatin1Char('\n'));
        for (QString &line : lines)
            if (line.endsWith(QLatin1Char('\r')))
                line.chop(1);
        lines = collectDefinitions(lines);
        QString body = blocks(lines, false);
        if (!m_footnoteOrder.isEmpty()) {
            body += QLatin1String("<section class=\"footnotes\">\n<hr>\n<ol>\n");
            for (const QString &id : std::as_const(m_footnoteOrder)) {
                const auto it = std::find_if(m_footnotes.begin(), m_footnotes.end(), [&](const Footnote &f) { return f.id == id; });
                QString content = it != m_footnotes.end() ? blocks(it->lines, true) : QString();
                content = content.trimmed();
                body += QStringLiteral("<li id=\"fn-%1\">%2 <a href=\"#fnref-%1\" class=\"footnote-back\">↩</a></li>\n")
                            .arg(attribute(id), content);
            }
            body += QLatin1String("</ol>\n</section>\n");
        }
        if (body.contains(QLatin1String("<!--wplus-toc-->")) || m_request.tableOfContents) {
            const QString toc = tableOfContents();
            if (body.contains(QLatin1String("<!--wplus-toc-->")))
                body.replace(QLatin1String("<!--wplus-toc-->"), toc);
            else
                body.prepend(toc);
        }
        return {body, m_title};
    }

private:
    // ---------------------------------------------------------------- definitions

    // Link reference definitions "[id]: url "title"" and footnotes "[^id]: text" (with their
    // indented lines); returns the other lines. Code fences are skipped.
    QStringList collectDefinitions(const QStringList &lines)
    {
        static const QRegularExpression reference(QStringLiteral(R"(^ {0,3}\[([^\]^][^\]]*)\]:\s*<?([^\s>]+)>?(?:\s+["'(](.*)["')])?\s*$)"));
        static const QRegularExpression footnote(QStringLiteral(R"(^ {0,3}\[\^([^\]]+)\]:\s?(.*)$)"));
        QStringList out;
        QString fence;
        for (qsizetype i = 0; i < lines.size(); ++i) {
            const QString &line = lines[i];
            const QString trimmed = line.trimmed();
            if (!fence.isEmpty()) {
                if (trimmed.startsWith(fence) && trimmed.count(fence[0]) == trimmed.size())
                    fence.clear();
                out << line;
                continue;
            }
            if (trimmed.startsWith(QLatin1String("```")) || trimmed.startsWith(QLatin1String("~~~"))) {
                qsizetype n = 0;
                while (n < trimmed.size() && trimmed[n] == trimmed[0])
                    ++n;
                fence = trimmed.left(n);
                out << line;
                continue;
            }
            if (const auto m = footnote.match(line); m.hasMatch()) {
                Footnote note{m.captured(1), {m.captured(2)}};
                while (i + 1 < lines.size() && (indentOf(lines[i + 1]) >= 4 || (blank(lines[i + 1]) && i + 2 < lines.size() && indentOf(lines[i + 2]) >= 4)))
                    note.lines << stripIndent(lines[++i], 4);
                m_footnotes.push_back(note);
                continue;
            }
            if (const auto m = reference.match(line); m.hasMatch()) {
                m_references.insert(normalizeLabel(m.captured(1)), {m.captured(2), m.captured(3)});
                continue;
            }
            out << line;
        }
        return out;
    }
    static QString normalizeLabel(const QString &label) { return label.simplified().toCaseFolded(); }

    // ---------------------------------------------------------------- blocks

    static bool isFence(const QString &line, QString *fence = nullptr, QString *info = nullptr)
    {
        if (indentOf(line) > 3)
            return false;
        const QString t = line.trimmed();
        if (!t.startsWith(QLatin1String("```")) && !t.startsWith(QLatin1String("~~~")))
            return false;
        qsizetype n = 0;
        while (n < t.size() && t[n] == t[0])
            ++n;
        if (fence)
            *fence = t.left(n);
        if (info)
            *info = t.mid(n).trimmed();
        return true;
    }
    static int atxLevel(const QString &line)
    {
        if (indentOf(line) > 3)
            return 0;
        const QString t = line.trimmed();
        int n = 0;
        while (n < t.size() && n < 7 && t[n] == QLatin1Char('#'))
            ++n;
        if (n < 1 || n > 6 || (n < t.size() && t[n] != QLatin1Char(' ')))
            return 0;
        return n;
    }
    static bool isRule(const QString &line)
    {
        if (indentOf(line) > 3)
            return false;
        QString t = line;
        t.remove(QLatin1Char(' '));
        t.remove(QLatin1Char('\t'));
        return t.size() >= 3 && (t.count(QLatin1Char('*')) == t.size() || t.count(QLatin1Char('-')) == t.size() || t.count(QLatin1Char('_')) == t.size());
    }
    // A list marker: its kind ('-', '*', '+' or '.'/')' for ordered), the start number, the
    // content's indent (columns); -1: none.
    static int listMarker(const QString &line, QChar *kind = nullptr, int *start = nullptr)
    {
        const int indent = indentOf(line);
        if (indent >= 4)
            return -1;
        const QString t = stripIndent(line, indent);
        if (t.size() >= 1 && (t[0] == QLatin1Char('-') || t[0] == QLatin1Char('*') || t[0] == QLatin1Char('+'))) {
            if (t.size() == 1 || t[1] == QLatin1Char(' ') || t[1] == QLatin1Char('\t')) {
                if (kind)
                    *kind = t[0];
                const int after = t.size() == 1 ? 1 : 1 + std::min(4, std::max(1, indentOf(QStringView(t).mid(1))));
                return indent + after;
            }
            return -1;
        }
        int d = 0;
        while (d < t.size() && d < 9 && t[d].isDigit())
            ++d;
        if (d > 0 && d < t.size() && (t[d] == QLatin1Char('.') || t[d] == QLatin1Char(')'))
            && (d + 1 == t.size() || t[d + 1] == QLatin1Char(' '))) {
            if (kind)
                *kind = t[d];
            if (start)
                *start = t.left(d).toInt();
            const int after = d + 1 + (d + 1 == t.size() ? 0 : std::min(4, std::max(1, indentOf(QStringView(t).mid(d + 1)))));
            return indent + after;
        }
        return -1;
    }
    static bool isTableDelimiter(const QString &line)
    {
        static const QRegularExpression delimiter(QStringLiteral(R"(^\s*\|?\s*:?-+:?\s*(\|\s*:?-+:?\s*)*\|?\s*$)"));
        return line.contains(QLatin1Char('-')) && delimiter.match(line).hasMatch() && (line.contains(QLatin1Char('|')) || line.contains(QLatin1Char(':')));
    }
    static QStringList tableCells(QString line)
    {
        line = line.trimmed();
        if (line.startsWith(QLatin1Char('|')))
            line.remove(0, 1);
        if (line.endsWith(QLatin1Char('|')) && !line.endsWith(QLatin1String("\\|")))
            line.chop(1);
        QStringList cells;
        QString cell;
        bool code = false;
        for (qsizetype i = 0; i < line.size(); ++i) {
            const QChar c = line[i];
            if (c == QLatin1Char('\\') && i + 1 < line.size() && line[i + 1] == QLatin1Char('|')) {
                cell += QLatin1Char('|');
                ++i;
            } else if (c == QLatin1Char('`')) {
                code = !code;
                cell += c;
            } else if (c == QLatin1Char('|') && !code) {
                cells << cell.trimmed();
                cell.clear();
            } else {
                cell += c;
            }
        }
        cells << cell.trimmed();
        return cells;
    }
    static bool isHtmlBlock(const QString &line)
    {
        static const QRegularExpression html(QStringLiteral(
            R"(^ {0,3}(<!--|<\/?(address|article|aside|blockquote|details|dialog|div|dl|dt|dd|fieldset|figcaption|figure|footer|form|h[1-6]|header|hr|li|main|nav|ol|p|pre|section|summary|table|tbody|td|th|thead|tr|ul|center|img|picture|video|audio|br|style|script)(\s|/?>|$)))"),
            QRegularExpression::CaseInsensitiveOption);
        return html.match(line).hasMatch();
    }
    bool startsBlock(const QString &line) const
    {
        return isFence(line) || atxLevel(line) > 0 || isRule(line) || line.trimmed().startsWith(QLatin1Char('>'))
               || listMarker(line) >= 0 || isHtmlBlock(line);
    }

    // The blocks of `lines`. `tight`: paragraphs without <p> (the items of a tight list).
    QString blocks(const QStringList &lines, bool tight)
    {
        QString out;
        QStringList paragraph;
        const auto flush = [&] {
            if (paragraph.isEmpty())
                return;
            QString text = paragraph.join(QLatin1Char('\n'));
            const QString html = inlines(text.trimmed());
            out += tight ? html + QLatin1Char('\n') : QStringLiteral("<p>%1</p>\n").arg(html);
            paragraph.clear();
        };
        for (qsizetype i = 0; i < lines.size(); ++i) {
            const QString &line = lines[i];
            if (blank(line)) {
                flush();
                continue;
            }
            QString fence;
            QString info;
            if (isFence(line, &fence, &info)) {
                flush();
                const int indent = indentOf(line);
                QStringList code;
                while (++i < lines.size()) {
                    const QString t = lines[i].trimmed();
                    if (indentOf(lines[i]) <= 3 && t.startsWith(fence) && t.count(fence[0]) == t.size())
                        break;
                    code << stripIndent(lines[i], indent);
                }
                out += codeBlock(info.section(QLatin1Char(' '), 0, 0), code.join(QLatin1Char('\n')));
                continue;
            }
            if (const int level = atxLevel(line)) {
                flush();
                QString text = line.trimmed().mid(level).trimmed();
                static const QRegularExpression closing(QStringLiteral(R"(\s+#+\s*$|^#+\s*$)"));
                text.remove(closing);
                out += heading(level, text);
                continue;
            }
            // Setext: a paragraph line underlined with === or ---.
            if (!paragraph.isEmpty() && indentOf(line) <= 3) {
                const QString t = line.trimmed();
                if (!t.isEmpty() && (t.count(QLatin1Char('=')) == t.size() || (t.count(QLatin1Char('-')) == t.size() && paragraph.size() >= 1))) {
                    const QString text = paragraph.join(QLatin1Char('\n')).trimmed();
                    paragraph.clear();
                    out += heading(t[0] == QLatin1Char('=') ? 1 : 2, text);
                    continue;
                }
            }
            if (isRule(line)) {
                flush();
                out += QLatin1String("<hr>\n");
                continue;
            }
            if (line.trimmed() == QLatin1String("[TOC]") || line.trimmed() == QLatin1String("[[_TOC_]]")) {
                flush();
                out += QLatin1String("<!--wplus-toc-->\n");
                continue;
            }
            if (indentOf(line) <= 3 && line.trimmed().startsWith(QLatin1Char('>'))) {
                flush();
                QStringList quoted;
                while (i < lines.size() && !blank(lines[i])
                       && (lines[i].trimmed().startsWith(QLatin1Char('>')) || !startsBlock(lines[i]))) {
                    QString t = stripIndent(lines[i], indentOf(lines[i]));
                    if (t.startsWith(QLatin1Char('>'))) {
                        t.remove(0, 1);
                        if (t.startsWith(QLatin1Char(' ')))
                            t.remove(0, 1);
                    }
                    quoted << t;
                    ++i;
                }
                --i;
                out += quote(quoted);
                continue;
            }
            if (listMarker(line) >= 0 && (paragraph.isEmpty() || !line.trimmed().startsWith(QLatin1Char('0')))) {
                flush();
                i = list(lines, i, out) - 1;
                continue;
            }
            if (isHtmlBlock(line)) {
                flush();
                // A comment runs to "-->", blank lines included; other HTML to a blank line.
                const bool comment = line.trimmed().startsWith(QLatin1String("<!--"))
                                     && !line.mid(line.indexOf(QLatin1String("<!--")) + 4).contains(QLatin1String("-->"));
                if (comment) {
                    out += lines[i++] + QLatin1Char('\n');
                    while (i < lines.size()) {
                        const bool closes = lines[i].contains(QLatin1String("-->"));
                        out += lines[i++] + QLatin1Char('\n');
                        if (closes)
                            break;
                    }
                }
                while (!comment && i < lines.size() && !blank(lines[i]))
                    out += filterTags(lines[i++]) + QLatin1Char('\n');
                --i;
                continue;
            }
            if (paragraph.isEmpty() && indentOf(line) >= 4) { // indented code
                QStringList code;
                while (i < lines.size() && (indentOf(lines[i]) >= 4 || blank(lines[i]))) {
                    code << stripIndent(lines[i], 4);
                    ++i;
                }
                while (!code.isEmpty() && blank(code.back()))
                    code.removeLast();
                --i;
                out += codeBlock(QString(), code.join(QLatin1Char('\n')));
                continue;
            }
            if (paragraph.isEmpty() && line.contains(QLatin1Char('|')) && i + 1 < lines.size() && isTableDelimiter(lines[i + 1])) {
                i = table(lines, i, out) - 1;
                continue;
            }
            paragraph << line;
        }
        flush();
        return out;
    }

    QString heading(int level, const QString &text)
    {
        // GitHub's ids: lower case, letters, digits, '-' and '_'; blanks become '-'; repeated get -1, -2.
        QString plain = inlines(text);
        static const QRegularExpression tags(QStringLiteral("<[^>]+>"));
        plain.remove(tags);
        plain.replace(QLatin1String("&amp;"), QLatin1String("&")).replace(QLatin1String("&lt;"), QLatin1String("<"))
            .replace(QLatin1String("&gt;"), QLatin1String(">")).replace(QLatin1String("&quot;"), QLatin1String("\""));
        QString id;
        for (const QChar c : plain.toLower()) {
            if (c.isLetterOrNumber() || c == QLatin1Char('-') || c == QLatin1Char('_'))
                id += c;
            else if (c == QLatin1Char(' '))
                id += QLatin1Char('-');
        }
        const QString base = id;
        for (int n = 1; m_ids.contains(id); ++n)
            id = base + QLatin1Char('-') + QString::number(n);
        m_ids.insert(id);
        m_headings.push_back({level, id, plain});
        if (m_title.isEmpty() && level == 1)
            m_title = plain;
        return QStringLiteral("<h%1 id=\"%2\">%3</h%1>\n").arg(level).arg(attribute(id), inlines(text));
    }

    QString codeBlock(const QString &language, const QString &code)
    {
        QString html;
        if (m_request.highlightCode && !language.isEmpty())
            html = m_request.highlightCode(language, code);
        if (html.isEmpty())
            html = escape(code);
        const QString cls = language.isEmpty() ? QString() : QStringLiteral(" class=\"language-%1\"").arg(attribute(language));
        return QStringLiteral("<pre><code%1>%2</code></pre>\n").arg(cls, html);
    }

    QString quote(const QStringList &lines)
    {
        // GitHub's alerts: "> [!NOTE]", TIP, IMPORTANT, WARNING, CAUTION.
        static const QRegularExpression alert(QStringLiteral(R"(^\[!(NOTE|TIP|IMPORTANT|WARNING|CAUTION)\]\s*$)"), QRegularExpression::CaseInsensitiveOption);
        if (!lines.isEmpty()) {
            if (const auto m = alert.match(lines.front().trimmed()); m.hasMatch()) {
                const QString kind = m.captured(1).toLower();
                QString title = kind;
                title[0] = title[0].toUpper();
                return QStringLiteral("<div class=\"alert alert-%1\"><p class=\"alert-title\">%2</p>\n%3</div>\n")
                    .arg(kind, title, blocks(lines.mid(1), false));
            }
        }
        return QStringLiteral("<blockquote>\n%1</blockquote>\n").arg(blocks(lines, false));
    }

    // A list starting at `start`; returns the line after it.
    qsizetype list(const QStringList &lines, qsizetype start, QString &out)
    {
        QChar kind;
        int number = 1;
        listMarker(lines[start], &kind, &number);
        const bool ordered = kind == QLatin1Char('.') || kind == QLatin1Char(')');
        std::vector<QStringList> items;
        bool loose = false;
        qsizetype i = start;
        while (i < lines.size()) {
            QChar itemKind;
            const int content = listMarker(lines[i], &itemKind);
            if (content < 0 || itemKind != kind)
                break;
            QStringList item;
            item << dropColumns(lines[i], content); // without the marker
            ++i;
            bool blankSeen = false;
            while (i < lines.size()) {
                const QString &line = lines[i];
                if (blank(line)) {
                    blankSeen = true;
                    item << QString();
                    ++i;
                    continue;
                }
                if (indentOf(line) >= content) { // part of the item (also nested lists)
                    if (blankSeen)
                        loose = true;
                    blankSeen = false;
                    item << stripIndent(line, content);
                    ++i;
                    continue;
                }
                if (!blankSeen && !startsBlock(line) && !blank(item.back())) { // a lazy continuation
                    item << line.trimmed();
                    ++i;
                    continue;
                }
                break;
            }
            while (!item.isEmpty() && item.back().isEmpty())
                item.removeLast();
            items.push_back(item);
            if (blankSeen && i < lines.size()) {
                QChar next;
                if (listMarker(lines[i], &next) >= 0 && next == kind)
                    loose = true; // a blank line between items
            }
            if (blankSeen && (i >= lines.size() || listMarker(lines[i]) < 0))
                break;
        }
        const QString startAttribute = ordered && number != 1 ? QStringLiteral(" start=\"%1\"").arg(number) : QString();
        bool tasks = false;
        QString itemsHtml;
        for (QStringList item : items) {
            QString checkbox;
            static const QRegularExpression task(QStringLiteral(R"(^\[([ xX])\]\s+)"));
            if (!item.isEmpty()) {
                if (const auto m = task.match(item.front()); m.hasMatch()) {
                    tasks = true;
                    const bool checked = m.captured(1) != QLatin1String(" ");
                    checkbox = QStringLiteral("<input type=\"checkbox\" disabled%1> ").arg(checked ? QStringLiteral(" checked") : QString());
                    item.front().remove(0, m.capturedLength());
                }
            }
            QString content = blocks(item, !loose).trimmed();
            itemsHtml += QStringLiteral("<li%1>%2%3</li>\n")
                             .arg(checkbox.isEmpty() ? QString() : QStringLiteral(" class=\"task-list-item\""), checkbox, content);
        }
        const QString tag = ordered ? QStringLiteral("ol") : QStringLiteral("ul");
        out += QStringLiteral("<%1%2%3>\n%4</%1>\n")
                   .arg(tag, startAttribute, tasks ? QStringLiteral(" class=\"contains-task-list\"") : QString(), itemsHtml);
        return i;
    }

    qsizetype table(const QStringList &lines, qsizetype start, QString &out)
    {
        const QStringList header = tableCells(lines[start]);
        const QStringList delimiters = tableCells(lines[start + 1]);
        QStringList aligns;
        for (const QString &d : delimiters) {
            const bool left = d.startsWith(QLatin1Char(':'));
            const bool right = d.endsWith(QLatin1Char(':'));
            aligns << (left && right ? QStringLiteral(" align=\"center\"") : right ? QStringLiteral(" align=\"right\"") : left ? QStringLiteral(" align=\"left\"") : QString());
        }
        QString html = QLatin1String("<table>\n<thead>\n<tr>\n");
        for (qsizetype c = 0; c < header.size(); ++c)
            html += QStringLiteral("<th%1>%2</th>\n").arg(c < aligns.size() ? aligns[c] : QString(), inlines(header[c]));
        html += QLatin1String("</tr>\n</thead>\n");
        qsizetype i = start + 2;
        bool body = false;
        for (; i < lines.size() && !blank(lines[i]) && !startsBlock(lines[i]); ++i) {
            if (!body) {
                html += QLatin1String("<tbody>\n");
                body = true;
            }
            const QStringList cells = tableCells(lines[i]);
            html += QLatin1String("<tr>\n");
            for (qsizetype c = 0; c < header.size(); ++c)
                html += QStringLiteral("<td%1>%2</td>\n").arg(c < aligns.size() ? aligns[c] : QString(), c < cells.size() ? inlines(cells[c]) : QString());
            html += QLatin1String("</tr>\n");
        }
        if (body)
            html += QLatin1String("</tbody>\n");
        out += html + QLatin1String("</table>\n");
        return i;
    }

    QString tableOfContents() const
    {
        if (m_headings.empty())
            return {};
        QString out = QLatin1String("<nav class=\"toc\">\n");
        int depth = 0;
        const int base = std::min_element(m_headings.begin(), m_headings.end(), [](const Heading &a, const Heading &b) { return a.level < b.level; })->level;
        for (const Heading &h : m_headings) {
            const int level = h.level - base + 1;
            while (depth < level) {
                out += QLatin1String("<ul>\n");
                ++depth;
            }
            while (depth > level) {
                out += QLatin1String("</ul>\n");
                --depth;
            }
            out += QStringLiteral("<li><a href=\"#%1\">%2</a></li>\n").arg(attribute(h.id), escape(h.text));
        }
        while (depth-- > 0)
            out += QLatin1String("</ul>\n");
        return out + QLatin1String("</nav>\n");
    }

    // ---------------------------------------------------------------- inlines

    QString inlines(const QString &text)
    {
        QString out;
        out.reserve(text.size() * 2);
        qsizetype i = 0;
        while (i < text.size()) {
            const QChar c = text[i];
            // Escapes.
            if (c == QLatin1Char('\\') && i + 1 < text.size()) {
                const QChar next = text[i + 1];
                if (next == QLatin1Char('\n')) {
                    out += QLatin1String("<br>\n");
                    i += 2;
                    continue;
                }
                if (next.isPunct() || next.isSymbol()) {
                    out += escape(QString(next));
                    i += 2;
                    continue;
                }
            }
            // Hard line breaks: two blanks before the line end.
            if (c == QLatin1Char('\n')) {
                if (out.endsWith(QLatin1String("  "))) {
                    while (out.endsWith(QLatin1Char(' ')))
                        out.chop(1);
                    out += QLatin1String("<br>\n");
                } else {
                    while (out.endsWith(QLatin1Char(' ')))
                        out.chop(1);
                    out += QLatin1Char('\n');
                }
                ++i;
                continue;
            }
            // Code spans.
            if (c == QLatin1Char('`')) {
                qsizetype n = 0;
                while (i + n < text.size() && text[i + n] == QLatin1Char('`'))
                    ++n;
                const QString ticks(n, QLatin1Char('`'));
                qsizetype close = text.indexOf(ticks, i + n);
                while (close >= 0 && close + n < text.size() && text[close + n] == QLatin1Char('`'))
                    close = text.indexOf(ticks, close + n + 1);
                if (close >= 0) {
                    QString code = text.mid(i + n, close - i - n);
                    code.replace(QLatin1Char('\n'), QLatin1Char(' '));
                    if (code.size() >= 2 && code.startsWith(QLatin1Char(' ')) && code.endsWith(QLatin1Char(' ')) && !code.trimmed().isEmpty())
                        code = code.mid(1, code.size() - 2);
                    out += QStringLiteral("<code>%1</code>").arg(escape(code));
                    i = close + n;
                    continue;
                }
                out += ticks;
                i += n;
                continue;
            }
            // Autolinks <https://...>, <mail@example.com>, and raw HTML tags.
            if (c == QLatin1Char('<')) {
                static const QRegularExpression autolink(QStringLiteral(R"(\G<([a-zA-Z][a-zA-Z0-9+.-]{1,31}:[^\s<>]*)>)"));
                static const QRegularExpression mail(QStringLiteral(R"(\G<([a-zA-Z0-9.!#$%&'*+/=?^_`{|}~-]+@[a-zA-Z0-9-]+(\.[a-zA-Z0-9-]+)*)>)"));
                static const QRegularExpression tag(QStringLiteral(R"(\G(<\/?[a-zA-Z][a-zA-Z0-9-]*(\s+[a-zA-Z_:][\w.:-]*(\s*=\s*("[^"]*"|'[^']*'|[^\s"'=<>`]+))?)*\s*\/?>|<!--.*?-->))"));
                if (const auto m = autolink.match(text, i, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption); m.hasMatch()) {
                    out += QStringLiteral("<a href=\"%1\">%2</a>").arg(attribute(safeUrl(m.captured(1))), escape(m.captured(1)));
                    i += m.capturedLength();
                    continue;
                }
                if (const auto m = mail.match(text, i, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption); m.hasMatch()) {
                    out += QStringLiteral("<a href=\"mailto:%1\">%2</a>").arg(attribute(m.captured(1)), escape(m.captured(1)));
                    i += m.capturedLength();
                    continue;
                }
                if (const auto m = tag.match(text, i, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption); m.hasMatch()) {
                    out += filterTags(m.captured(0)); // raw HTML stays (GFM's disallowed tags as text)
                    i += m.capturedLength();
                    continue;
                }
            }
            // Images and links.
            if (c == QLatin1Char('!') && i + 1 < text.size() && text[i + 1] == QLatin1Char('[')) {
                if (const qsizetype end = link(text, i + 1, true, out); end > 0) {
                    i = end;
                    continue;
                }
            }
            if (c == QLatin1Char('[')) {
                if (i + 1 < text.size() && text[i + 1] == QLatin1Char('^')) { // a footnote reference
                    const qsizetype close = text.indexOf(QLatin1Char(']'), i + 2);
                    const QString id = close > 0 ? text.mid(i + 2, close - i - 2) : QString();
                    if (!id.isEmpty() && std::any_of(m_footnotes.begin(), m_footnotes.end(), [&](const Footnote &f) { return f.id == id; })) {
                        if (!m_footnoteOrder.contains(id))
                            m_footnoteOrder << id;
                        const int number = int(m_footnoteOrder.indexOf(id)) + 1;
                        out += QStringLiteral("<sup><a href=\"#fn-%1\" id=\"fnref-%1\">%2</a></sup>").arg(attribute(id)).arg(number);
                        i = close + 1;
                        continue;
                    }
                }
                if (const qsizetype end = link(text, i, false, out); end > 0) {
                    i = end;
                    continue;
                }
            }
            // Emphasis and strikethrough.
            if (c == QLatin1Char('*') || c == QLatin1Char('_') || c == QLatin1Char('~')) {
                if (const qsizetype end = emphasis(text, i, out); end > 0) {
                    i = end;
                    continue;
                }
            }
            // Bare URLs (GitHub): https://..., www....
            if ((c == QLatin1Char('h') || c == QLatin1Char('w')) && (i == 0 || !text[i - 1].isLetterOrNumber())) {
                static const QRegularExpression url(QStringLiteral(R"(\G(https?://|www\.)[^\s<]*[^\s<?!.,:*_~)'"])"));
                if (const auto m = url.match(text, i, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption); m.hasMatch()) {
                    const QString target = m.captured(0).startsWith(QLatin1String("www.")) ? QStringLiteral("http://") + m.captured(0) : m.captured(0);
                    out += QStringLiteral("<a href=\"%1\">%2</a>").arg(attribute(target), escape(m.captured(0)));
                    i += m.capturedLength();
                    continue;
                }
            }
            // Emoji shortcodes.
            if (c == QLatin1Char(':')) {
                const qsizetype close = text.indexOf(QLatin1Char(':'), i + 1);
                if (close > i + 1 && close - i < 40) {
                    const QString name = text.mid(i + 1, close - i - 1);
                    static const QRegularExpression word(QStringLiteral(R"(^[a-z0-9_+-]+$)"));
                    if (word.match(name).hasMatch()) {
                        const QString emoji = markdownEmoji(name.toUtf8());
                        if (!emoji.isEmpty()) {
                            out += emoji;
                            i = close + 1;
                            continue;
                        }
                    }
                }
            }
            // Entities stay; everything else escaped.
            if (c == QLatin1Char('&')) {
                static const QRegularExpression entity(QStringLiteral(R"(\G&(#[0-9]{1,7}|#[xX][0-9a-fA-F]{1,6}|[a-zA-Z][a-zA-Z0-9]{1,31});)"));
                if (const auto m = entity.match(text, i, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption); m.hasMatch()) {
                    out += m.captured(0);
                    i += m.capturedLength();
                    continue;
                }
            }
            out += escape(QString(c));
            ++i;
        }
        return out;
    }

    // [text](url "title"), [text][id], [text][], [text] (a defined id); images with `image`.
    // Returns the end, or -1 (then '[' is plain text).
    qsizetype link(const QString &text, qsizetype open, bool image, QString &out)
    {
        // The matching ']' (nested brackets, not inside code spans).
        int depth = 0;
        qsizetype close = -1;
        for (qsizetype k = open; k < text.size(); ++k) {
            const QChar c = text[k];
            if (c == QLatin1Char('\\')) {
                ++k;
                continue;
            }
            if (c == QLatin1Char('`')) {
                const qsizetype end = text.indexOf(QLatin1Char('`'), k + 1);
                if (end > 0)
                    k = end;
                continue;
            }
            if (c == QLatin1Char('['))
                ++depth;
            else if (c == QLatin1Char(']') && --depth == 0) {
                close = k;
                break;
            }
        }
        if (close < 0)
            return -1;
        const QString label = text.mid(open + 1, close - open - 1);
        QString url;
        QString title;
        qsizetype end = -1;
        if (close + 1 < text.size() && text[close + 1] == QLatin1Char('(')) {
            static const QRegularExpression destination(QStringLiteral(R"(\G\(\s*(<[^>]*>|[^\s()]*(?:\([^\s()]*\)[^\s()]*)*)(?:\s+("[^"]*"|'[^']*'|\([^)]*\)))?\s*\))"));
            const auto m = destination.match(text, close + 1, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption);
            if (!m.hasMatch())
                return -1;
            url = m.captured(1);
            if (url.startsWith(QLatin1Char('<')))
                url = url.mid(1, url.size() - 2);
            title = m.captured(2);
            if (!title.isEmpty())
                title = title.mid(1, title.size() - 2);
            end = close + 1 + m.capturedLength();
        } else {
            QString id = label;
            end = close + 1;
            if (close + 1 < text.size() && text[close + 1] == QLatin1Char('[')) {
                const qsizetype refClose = text.indexOf(QLatin1Char(']'), close + 2);
                if (refClose > 0) {
                    const QString ref = text.mid(close + 2, refClose - close - 2);
                    if (!ref.isEmpty())
                        id = ref;
                    end = refClose + 1;
                }
            }
            const auto it = m_references.find(normalizeLabel(id));
            if (it == m_references.end())
                return -1;
            url = it->first;
            title = it->second;
        }
        const QString titleAttribute = title.isEmpty() ? QString() : QStringLiteral(" title=\"%1\"").arg(attribute(title));
        if (image) {
            QString source = safeUrl(url); // the author's address; an embedded picture replaces it
            if (m_request.imageSource) {
                const QString resolved = m_request.imageSource(url);
                if (!resolved.isEmpty())
                    source = resolved;
            }
            QString alt = inlines(label);
            static const QRegularExpression tags(QStringLiteral("<[^>]+>"));
            alt.remove(tags);
            out += QStringLiteral("<img src=\"%1\" alt=\"%2\"%3>").arg(attribute(source), alt, titleAttribute);
        } else {
            out += QStringLiteral("<a href=\"%1\"%2>%3</a>").arg(attribute(safeUrl(url)), titleAttribute, inlines(label));
        }
        return end;
    }

    // *em*, **strong**, ***both***, _em_, __strong__, ~~del~~ with a matching closing run.
    qsizetype emphasis(const QString &text, qsizetype i, QString &out)
    {
        const QChar c = text[i];
        qsizetype n = 0;
        while (i + n < text.size() && text[i + n] == c)
            ++n;
        if (c == QLatin1Char('~') && n != 2)
            return -1;
        n = std::min<qsizetype>(n, 3);
        const qsizetype after = i + n;
        if (after >= text.size() || text[after].isSpace())
            return -1; // not left-flanking
        if (c == QLatin1Char('_') && i > 0 && text[i - 1].isLetterOrNumber())
            return -1; // intraword _ stays
        // The closing run: not after a blank, the same length.
        for (qsizetype k = after + 1; k < text.size(); ++k) {
            if (text[k] == QLatin1Char('\\')) {
                ++k;
                continue;
            }
            if (text[k] == QLatin1Char('`')) { // skip code spans
                const qsizetype end = text.indexOf(QLatin1Char('`'), k + 1);
                if (end > 0)
                    k = end;
                continue;
            }
            if (text[k] != c || text[k - 1].isSpace())
                continue;
            qsizetype m = 0;
            while (k + m < text.size() && text[k + m] == c)
                ++m;
            if (m < n) {
                k += m - 1;
                continue;
            }
            if (c == QLatin1Char('_') && k + n < text.size() && text[k + n].isLetterOrNumber())
                continue;
            const QString inner = inlines(text.mid(after, k - after));
            if (c == QLatin1Char('~'))
                out += QStringLiteral("<del>%1</del>").arg(inner);
            else if (n == 1)
                out += QStringLiteral("<em>%1</em>").arg(inner);
            else if (n == 2)
                out += QStringLiteral("<strong>%1</strong>").arg(inner);
            else
                out += QStringLiteral("<em><strong>%1</strong></em>").arg(inner);
            return k + n;
        }
        return -1;
    }

    const HtmlExportRequest &m_request;
    QHash<QString, std::pair<QString, QString>> m_references;
    std::vector<Footnote> m_footnotes;
    QStringList m_footnoteOrder;
    std::vector<Heading> m_headings;
    QSet<QString> m_ids;
    QString m_title;
};

} // namespace

HtmlExport markdownToHtml(QByteArrayView text, const HtmlExportRequest &request)
{
    Converter converter(request);
    return converter.run(QString::fromUtf8(text));
}

} // namespace wplus
