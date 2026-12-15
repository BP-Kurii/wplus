#include "XmlPlugin.h"

#include "JsonPlugin.h"
#include "SimpleSettingsPage.h"

#include <QRegularExpression>
#include <QCheckBox>
#include <QLabel>
#include <QVBoxLayout>

#include <QCoreApplication>
#include <QFileInfo>
#include <QSet>

#include <algorithm>
#include <map>

namespace wplus {

namespace {

QString message(const char *text)
{
    return QCoreApplication::translate("wplus::XmlFormat", text);
}

bool isBlank(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

bool isNameStart(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == ':' || quint8(c) >= 0x80;
}

bool isNameChar(char c)
{
    return isNameStart(c) || (c >= '0' && c <= '9') || c == '-' || c == '.';
}

qsizetype nameEnd(QByteArrayView text, qsizetype i)
{
    while (i < text.size() && isNameChar(text[i]))
        ++i;
    return i;
}

qsizetype skipBlanks(QByteArrayView text, qsizetype i)
{
    while (i < text.size() && isBlank(text[i]))
        ++i;
    return i;
}

bool startsWithAt(QByteArrayView text, qsizetype i, QByteArrayView what)
{
    return i + what.size() <= text.size() && text.sliced(i, what.size()) == what;
}

QByteArray lower(QByteArrayView text)
{
    return text.toByteArray().toLower();
}

// HTML elements without an end tag, and those whose end tag may be left out.
bool isVoid(const QByteArray &name)
{
    static const QSet<QByteArray> names{"area", "base", "br", "col", "embed", "hr", "img", "input",
                                        "link", "meta", "param", "source", "track", "wbr"};
    return names.contains(name);
}

bool hasOptionalEnd(const QByteArray &name)
{
    static const QSet<QByteArray> names{"li", "dt", "dd", "p", "option", "optgroup", "tr", "td", "th", "thead",
                                        "tbody", "tfoot", "colgroup", "rt", "rp", "caption", "html", "head", "body"};
    return names.contains(name);
}

// Elements whose content is not HTML: everything up to their end tag is text.
bool isRawText(const QByteArray &name)
{
    return name == "script" || name == "style" || name == "textarea" || name == "title";
}

// A new <li> ends an open <li>, a new <td> an open <td> or <th>, ...
bool closesImplicitly(const QByteArray &open, const QByteArray &next)
{
    if (open == next)
        return open == "li" || open == "p" || open == "option" || open == "tr" || open == "dt" || open == "dd";
    if ((open == "td" || open == "th") && (next == "td" || next == "th" || next == "tr"))
        return true;
    if ((open == "dt" || open == "dd") && (next == "dt" || next == "dd"))
        return true;
    static const QSet<QByteArray> blocks{"div", "ul", "ol", "table", "h1", "h2", "h3", "h4", "h5", "h6", "pre",
                                         "blockquote", "form", "section", "article", "header", "footer", "nav", "hr"};
    return open == "p" && blocks.contains(next);
}

const QList<QByteArray> &htmlElements()
{
    static const QList<QByteArray> names{
        "a", "abbr", "article", "aside", "audio", "b", "blockquote", "body", "br", "button", "canvas", "caption",
        "code", "dd", "details", "div", "dl", "dt", "em", "fieldset", "figcaption", "figure", "footer", "form", "h1",
        "h2", "h3", "h4", "h5", "h6", "head", "header", "hr", "html", "i", "iframe", "img", "input", "label", "legend",
        "li", "link", "main", "meta", "nav", "ol", "option", "p", "pre", "script", "section", "select", "small", "span",
        "strong", "style", "summary", "table", "tbody", "td", "template", "textarea", "tfoot", "th", "thead", "title",
        "tr", "u", "ul", "video"};
    return names;
}

QList<QByteArray> htmlAttributes(const QByteArray &element)
{
    QList<QByteArray> names{"class", "id", "style", "title", "lang"};
    static const std::map<QByteArray, QList<QByteArray>> specific{
        {"a", {"href", "target", "rel", "download"}},
        {"img", {"src", "alt", "width", "height", "loading"}},
        {"input", {"type", "name", "value", "placeholder", "checked", "disabled", "required"}},
        {"button", {"type", "name", "value", "disabled"}},
        {"form", {"action", "method", "enctype"}},
        {"link", {"rel", "href", "type"}},
        {"meta", {"name", "content", "charset"}},
        {"script", {"src", "type", "defer", "async"}},
        {"label", {"for"}},
        {"select", {"name", "multiple", "disabled"}},
        {"option", {"value", "selected"}},
        {"td", {"colspan", "rowspan"}},
        {"th", {"colspan", "rowspan", "scope"}},
        {"iframe", {"src", "width", "height", "title"}},
        {"textarea", {"name", "rows", "cols", "placeholder"}},
    };
    if (const auto it = specific.find(element); it != specific.end())
        names = it->second + names;
    return names;
}

// ---------------------------------------------------------------- highlighting

class XmlHighlighter : public SyntaxHighlighter
{
public:
    void highlightLine(QByteArrayView line, std::vector<Token> &tokens) const override
    {
        const qsizetype end = line.size();
        qsizetype i = 0;
        // A line of a tag that started above: name="value" ... >
        bool inTag = false;
        {
            const qsizetype first = skipBlanks(line, 0);
            const qsizetype name = nameEnd(line, first);
            const qsizetype equals = skipBlanks(line, name);
            if (name > first && equals < end && line[equals] == '=') {
                const qsizetype quote = skipBlanks(line, equals + 1);
                inTag = quote < end && (line[quote] == '"' || line[quote] == '\'');
            }
        }
        while (i < end) {
            if (inTag) {
                i = skipBlanks(line, i);
                if (i >= end)
                    return;
                if (startsWithAt(line, i, "/>") || startsWithAt(line, i, "?>")) {
                    tokens.push_back({i, 2, TokenKind::Punctuation, 0});
                    i += 2;
                    inTag = false;
                    continue;
                }
                if (line[i] == '>') {
                    tokens.push_back({i, 1, TokenKind::Punctuation, 0});
                    ++i;
                    inTag = false;
                    continue;
                }
                if (line[i] == '"' || line[i] == '\'') {
                    const qsizetype close = line.sliced(0, end).indexOf(line[i], i + 1);
                    const qsizetype stop = close < 0 ? end : close + 1;
                    tokens.push_back({i, stop - i, TokenKind::String, 0});
                    i = stop;
                    continue;
                }
                if (line[i] == '=') {
                    tokens.push_back({i, 1, TokenKind::Punctuation, 0});
                    const qsizetype value = skipBlanks(line, i + 1);
                    if (value < end && line[value] != '"' && line[value] != '\'' && line[value] != '>') { // unquoted (HTML)
                        qsizetype stop = value;
                        while (stop < end && !isBlank(line[stop]) && line[stop] != '>')
                            ++stop;
                        tokens.push_back({value, stop - value, TokenKind::String, 0});
                        i = stop;
                    } else {
                        i = value;
                    }
                    continue;
                }
                qsizetype stop = i;
                while (stop < end && !isBlank(line[stop]) && line[stop] != '=' && line[stop] != '>'
                       && !startsWithAt(line, stop, "/>"))
                    ++stop;
                if (stop == i)
                    stop = i + 1;
                tokens.push_back({i, stop - i, TokenKind::Attribute, 0});
                i = stop;
                continue;
            }
            const qsizetype lt = line.sliced(0, end).indexOf('<', i);
            // Entities in the text: &amp; &#228;
            for (qsizetype amp = line.sliced(0, lt < 0 ? end : lt).indexOf('&', i); amp >= 0;
                 amp = line.sliced(0, lt < 0 ? end : lt).indexOf('&', amp + 1)) {
                const qsizetype semicolon = line.sliced(0, lt < 0 ? end : lt).indexOf(';', amp);
                if (semicolon > amp && semicolon - amp <= 12)
                    tokens.push_back({amp, semicolon + 1 - amp, TokenKind::Number, 0});
            }
            if (lt < 0)
                return;
            i = lt;
            if (startsWithAt(line, i, "<!--")) {
                const qsizetype close = line.sliced(0, end).indexOf("-->", i + 4);
                const qsizetype stop = close < 0 ? end : close + 3;
                tokens.push_back({i, stop - i, TokenKind::Comment, 0});
                i = stop;
            } else if (startsWithAt(line, i, "<![CDATA[")) {
                tokens.push_back({i, 9, TokenKind::Punctuation, 0});
                const qsizetype close = line.sliced(0, end).indexOf("]]>", i + 9);
                const qsizetype stop = close < 0 ? end : close;
                if (stop > i + 9)
                    tokens.push_back({i + 9, stop - i - 9, TokenKind::String, 0});
                if (close >= 0)
                    tokens.push_back({close, 3, TokenKind::Punctuation, 0});
                i = close < 0 ? end : close + 3;
            } else if (startsWithAt(line, i, "</")) {
                tokens.push_back({i, 2, TokenKind::Punctuation, 0});
                const qsizetype stop = nameEnd(line, i + 2);
                if (stop > i + 2)
                    tokens.push_back({i + 2, stop - i - 2, TokenKind::Tag, 0});
                const qsizetype gt = skipBlanks(line, stop);
                if (gt < end && line[gt] == '>') {
                    tokens.push_back({gt, 1, TokenKind::Punctuation, 0});
                    i = gt + 1;
                } else {
                    i = std::max(stop, i + 2);
                }
            } else if (startsWithAt(line, i, "<?") || startsWithAt(line, i, "<!")) {
                tokens.push_back({i, 2, TokenKind::Punctuation, 0});
                const qsizetype stop = nameEnd(line, i + 2);
                if (stop > i + 2)
                    tokens.push_back({i + 2, stop - i - 2, TokenKind::Tag, 0});
                i = stop;
                inTag = true;
            } else if (i + 1 < end && isNameStart(line[i + 1])) {
                tokens.push_back({i, 1, TokenKind::Punctuation, 0});
                const qsizetype stop = nameEnd(line, i + 1);
                tokens.push_back({i + 1, stop - i - 1, TokenKind::Tag, 0});
                i = stop;
                inTag = true;
            } else {
                ++i; // "a < b": not a tag
            }
        }
    }
};

// ---------------------------------------------------------------- the structure

class Parser
{
public:
    Parser(QByteArrayView text, bool html, const std::atomic_bool &cancelled, const XmlFormat::Options &options)
        : m_text(text)
        , m_html(html)
        , m_cancelled(cancelled)
        , m_strict(html && options.strictHtml)
        , m_warnIds(options.warnDuplicateIds)
    {
    }

    StructureTree run()
    {
        qsizetype pos = 0;
        while (pos < m_text.size() && !m_cancelled) {
            const qsizetype lt = m_text.indexOf('<', pos);
            text(pos, lt < 0 ? m_text.size() : lt);
            if (lt < 0)
                break;
            pos = markup(lt);
        }
        // Elements still open at the end.
        while (!m_stack.empty()) {
            const int node = m_stack.back();
            m_stack.pop_back();
            StructureNode &element = m_tree.nodes[size_t(node)];
            if (m_html && !m_strict && hasOptionalEnd(name(element))) {
                element.end = std::max(element.end, m_contentEnd);
            } else {
                element.closed = false;
                element.end = m_text.size();
                error(element.nameStart, element.nameLength,
                      message(QT_TRANSLATE_NOOP("wplus::XmlFormat", "The element <%1> is not closed"))
                          .arg(QString::fromUtf8(m_text.sliced(element.nameStart, element.nameLength).toByteArray())));
            }
        }
        std::sort(m_tree.errors.begin(), m_tree.errors.end(),
                  [](const SyntaxError &a, const SyntaxError &b) { return a.offset < b.offset; });
        std::sort(m_tree.ranges.begin(), m_tree.ranges.end(),
                  [](const StyledRange &a, const StyledRange &b) { return a.start < b.start; });
        return std::move(m_tree);
    }

private:
    void error(qint64 offset, qint64 length, const QString &text)
    {
        if (m_tree.errors.size() < XmlFormat::kMaxErrors)
            m_tree.errors.push_back({offset, length, text});
    }

    // An id="..." value seen before in the document: a warning.
    void checkId(qsizetype from, qsizetype to)
    {
        const QByteArrayView id = m_text.sliced(from, to - from);
        if (id.trimmed().isEmpty())
            return;
        if (m_ids.contains(id)) {
            if (m_tree.errors.size() < XmlFormat::kMaxErrors)
                m_tree.errors.push_back({from, to - from,
                                         message(QT_TRANSLATE_NOOP("wplus::XmlFormat", "The id \"%1\" is used twice in the document"))
                                             .arg(QString::fromUtf8(id.toByteArray())),
                                         SyntaxError::Severity::Warning});
            return;
        }
        m_ids.insert(id);
    }

    QByteArray name(const StructureNode &node) const
    {
        const QByteArray bytes = m_text.sliced(node.nameStart, node.nameLength).toByteArray();
        return m_html ? bytes.toLower() : bytes;
    }

    // Text between tags: in XML a bare & must be an entity.
    void text(qsizetype from, qsizetype to)
    {
        qsizetype last = to;
        while (last > from && isBlank(m_text[last - 1]))
            --last;
        if (last > from)
            m_contentEnd = last;
        if (m_html)
            return;
        for (qsizetype amp = m_text.sliced(0, to).indexOf('&', from); amp >= 0; amp = m_text.sliced(0, to).indexOf('&', amp + 1)) {
            qsizetype i = amp + 1;
            if (i < to && m_text[i] == '#')
                ++i;
            const qsizetype stop = nameEnd(m_text.sliced(0, to), i);
            if (stop == i || stop >= to || m_text[stop] != ';')
                error(amp, 1, message(QT_TRANSLATE_NOOP("wplus::XmlFormat", "A bare & is not allowed in XML: write &amp;")));
        }
    }

    // Something starting with '<' at lt; returns where the text goes on.
    qsizetype markup(qsizetype lt)
    {
        const auto block = [&](QByteArrayView open, QByteArrayView close, TokenKind kind, const char *unclosed) -> qsizetype {
            const qsizetype end = m_text.indexOf(close, lt + open.size());
            if (end < 0) {
                error(lt, open.size(), message(unclosed));
                if (kind != TokenKind::Plain)
                    m_tree.ranges.push_back({lt, qint64(m_text.size()), kind, 0});
                return m_text.size();
            }
            if (m_text.sliced(lt, end - lt).contains('\n')) // the lines in between are not markup
                m_tree.ranges.push_back({lt, qint64(end + close.size()), kind, 0});
            m_contentEnd = end + close.size();
            return end + close.size();
        };
        if (startsWithAt(m_text, lt, "<!--"))
            return block("<!--", "-->", TokenKind::Comment, QT_TRANSLATE_NOOP("wplus::XmlFormat", "The comment is not closed"));
        if (startsWithAt(m_text, lt, "<![CDATA["))
            return block("<![CDATA[", "]]>", TokenKind::String, QT_TRANSLATE_NOOP("wplus::XmlFormat", "The CDATA section is not closed"));
        if (startsWithAt(m_text, lt, "<?"))
            return block("<?", "?>", TokenKind::Plain, QT_TRANSLATE_NOOP("wplus::XmlFormat", "The tag is not closed"));
        if (startsWithAt(m_text, lt, "<!")) {
            const qsizetype gt = m_text.indexOf('>', lt);
            m_contentEnd = gt < 0 ? m_text.size() : gt + 1;
            return gt < 0 ? m_text.size() : gt + 1;
        }
        if (startsWithAt(m_text, lt, "</"))
            return endTag(lt);
        if (lt + 1 < m_text.size() && isNameStart(m_text[lt + 1]))
            return startTag(lt);
        if (!m_html)
            error(lt, 1, message(QT_TRANSLATE_NOOP("wplus::XmlFormat", "A bare < is not allowed in XML: write &lt;")));
        return lt + 1;
    }

    // Where a tag ends ('>' after `from`, outside quotes), or -1 if a '<' or the end comes first.
    qsizetype tagEnd(qsizetype from) const
    {
        for (qsizetype i = from; i < m_text.size(); ++i) {
            const char c = m_text[i];
            if (c == '"' || c == '\'') {
                const qsizetype close = m_text.indexOf(c, i + 1);
                if (close < 0)
                    return -1;
                i = close;
            } else if (c == '>') {
                return i;
            } else if (c == '<') {
                return -1;
            }
        }
        return -1;
    }

    qsizetype startTag(qsizetype lt)
    {
        const qsizetype nameStop = nameEnd(m_text, lt + 1);
        const QByteArray tagName = m_html ? lower(m_text.sliced(lt + 1, nameStop - lt - 1))
                                          : m_text.sliced(lt + 1, nameStop - lt - 1).toByteArray();
        const qsizetype gt = tagEnd(nameStop);
        if (gt < 0) {
            qsizetype stop = nameStop;
            while (stop < m_text.size() && m_text[stop] != '<' && m_text[stop] != '\n')
                ++stop;
            error(m_contentEnd = stop, 0, message(QT_TRANSLATE_NOOP("wplus::XmlFormat", "The tag is not closed: \">\" is missing")));
            return stop;
        }
        // HTML: a new <li> ends the open one, a block ends an open <p>, ...
        while (m_html && !m_strict && !m_stack.empty() && closesImplicitly(name(m_tree.nodes[size_t(m_stack.back())]), tagName)) {
            m_tree.nodes[size_t(m_stack.back())].end = std::max(m_tree.nodes[size_t(m_stack.back())].end, m_contentEnd);
            m_stack.pop_back();
        }
        const int parent = m_stack.empty() ? -1 : m_stack.back();
        if (parent < 0 && !m_html) {
            if (m_hadRoot)
                error(lt + 1, nameStop - lt - 1, message(QT_TRANSLATE_NOOP("wplus::XmlFormat", "XML allows only one root element")));
            m_hadRoot = true;
        }
        const int node = addNode(StructureNode::Kind::Element, lt, gt + 1, parent, lt + 1, int(nameStop - lt - 1));
        attributes(node, nameStop, gt);
        m_contentEnd = gt + 1;
        const bool selfClosing = m_text[gt - 1] == '/';
        if (selfClosing || (m_html && isVoid(tagName)))
            return gt + 1;
        if (m_html && isRawText(tagName)) {
            // Up to </script> etc., whatever is in between.
            const QByteArray close = "</" + tagName;
            qsizetype end = gt + 1;
            for (;;) {
                if (m_lowerText.isEmpty())
                    m_lowerText = lower(m_text); // once per analysis: end tags in any case
                end = m_lowerText.indexOf(close, end);
                if (end < 0 || end + close.size() >= m_text.size() || !isNameChar(m_text[end + close.size()]))
                    break;
                ++end;
            }
            if (end < 0) {
                m_stack.push_back(node);
                return m_text.size();
            }
            if (tagName == "script" || tagName == "style")
                m_tree.ranges.push_back({gt + 1, qint64(end), TokenKind::Plain, 0});
            m_stack.push_back(node);
            m_contentEnd = end;
            return end; // the end tag is handled next
        }
        m_stack.push_back(node);
        return gt + 1;
    }

    void attributes(int node, qsizetype from, qsizetype gt)
    {
        QSet<QByteArray> seen;
        qsizetype i = from;
        while (i < gt) {
            i = skipBlanks(m_text, i);
            if (i >= gt || m_text[i] == '/' || m_text[i] == '?')
                break;
            const qsizetype stop = nameEnd(m_text, i);
            if (stop == i) {
                error(i, 1, message(QT_TRANSLATE_NOOP("wplus::XmlFormat", "Unexpected character in the tag")));
                ++i;
                continue;
            }
            const QByteArray attribute = m_html ? lower(m_text.sliced(i, stop - i)) : m_text.sliced(i, stop - i).toByteArray();
            if (seen.contains(attribute))
                error(i, stop - i,
                      message(QT_TRANSLATE_NOOP("wplus::XmlFormat", "The attribute \"%1\" is used twice")).arg(QString::fromUtf8(attribute)));
            seen.insert(attribute);
            qsizetype end = stop;
            const qsizetype equals = skipBlanks(m_text, stop);
            if (equals < gt && m_text[equals] == '=') {
                const qsizetype value = skipBlanks(m_text, equals + 1);
                if (value < gt && (m_text[value] == '"' || m_text[value] == '\'')) {
                    end = m_text.indexOf(m_text[value], value + 1) + 1;
                    if (m_warnIds && end > value + 1 && (attribute == "id" || attribute == "xml:id"))
                        checkId(value + 1, end - 1);
                } else {
                    end = value;
                    while (end < gt && !isBlank(m_text[end]) && !(m_text[end] == '/' && end + 1 == gt))
                        ++end;
                    if (!m_html)
                        error(value, end - value,
                              message(QT_TRANSLATE_NOOP("wplus::XmlFormat", "Attribute values must be in quotes in XML")));
                }
            } else if (!m_html) {
                error(stop, 0, message(QT_TRANSLATE_NOOP("wplus::XmlFormat", "The attribute needs a value: =\"...\"")));
            }
            addNode(StructureNode::Kind::Scalar, i, std::max(end, stop), node, i, int(stop - i));
            i = std::max(end, stop);
        }
    }

    qsizetype endTag(qsizetype lt)
    {
        const qsizetype nameStop = nameEnd(m_text, lt + 2);
        const qsizetype gt = skipBlanks(m_text, nameStop);
        if (gt >= m_text.size() || m_text[gt] != '>') {
            error(nameStop, 0, message(QT_TRANSLATE_NOOP("wplus::XmlFormat", "The tag is not closed: \">\" is missing")));
            return nameStop;
        }
        const QByteArray tagName = m_html ? lower(m_text.sliced(lt + 2, nameStop - lt - 2))
                                          : m_text.sliced(lt + 2, nameStop - lt - 2).toByteArray();
        // Which open element does it close?
        int match = -1;
        for (int k = int(m_stack.size()) - 1; k >= 0; --k) {
            if (name(m_tree.nodes[size_t(m_stack[size_t(k)])]) == tagName) {
                match = k;
                break;
            }
        }
        if (match < 0) {
            if (!(m_html && isVoid(tagName)))
                error(lt + 2, nameStop - lt - 2,
                      message(QT_TRANSLATE_NOOP("wplus::XmlFormat", "</%1> has no start tag")).arg(QString::fromUtf8(tagName)));
            m_contentEnd = gt + 1;
            return gt + 1;
        }
        // Elements opened after it and not closed: their end tags are missing.
        while (int(m_stack.size()) - 1 > match) {
            StructureNode &open = m_tree.nodes[size_t(m_stack.back())];
            if (!(m_html && !m_strict && hasOptionalEnd(name(open)))) {
                open.closed = false;
                error(lt, 0, message(QT_TRANSLATE_NOOP("wplus::XmlFormat", "</%1> is missing"))
                                 .arg(QString::fromUtf8(m_text.sliced(open.nameStart, open.nameLength).toByteArray())));
            }
            open.end = std::max(open.end, m_contentEnd);
            m_stack.pop_back();
        }
        m_tree.nodes[size_t(m_stack.back())].end = gt + 1;
        m_stack.pop_back();
        m_contentEnd = gt + 1;
        return gt + 1;
    }

    int addNode(StructureNode::Kind kind, qint64 start, qint64 end, int parent, qint64 nameStart, int nameLength)
    {
        StructureNode node;
        node.kind = kind;
        node.start = start;
        node.end = end;
        node.parent = parent;
        node.nameStart = nameStart;
        node.nameLength = nameLength;
        if (parent >= 0) {
            StructureNode &owner = m_tree.nodes[size_t(parent)];
            node.depth = owner.depth + 1;
            node.index = owner.childCount++;
        }
        m_tree.nodes.push_back(node);
        return int(m_tree.nodes.size()) - 1;
    }

    QByteArrayView m_text;
    bool m_html;
    bool m_strict = false;  // HTML checked like XHTML
    bool m_warnIds = true;
    QSet<QByteArrayView> m_ids; // id values seen so far
    const std::atomic_bool &m_cancelled;
    StructureTree m_tree;
    std::vector<int> m_stack; // open elements
    qint64 m_contentEnd = 0;  // end of the last tag or text (implicitly closed elements end there)
    bool m_hadRoot = false;
    QByteArray m_lowerText; // HTML: the text in lower case, made when a <script> needs it
};

// ---------------------------------------------------------------- completion helpers

template<typename F>
void forEachChild(const std::vector<StructureNode> &nodes, int parent, int &budget, F f)
{
    for (size_t i = size_t(parent) + 1; i < nodes.size() && budget > 0; ++i, --budget) {
        if (nodes[i].depth <= nodes[size_t(parent)].depth)
            break;
        if (nodes[i].parent == parent)
            f(int(i));
    }
}

// The element a tag at `tagStart` is written in: the innermost element that starts before it
// and is still open there (also an element left open at the end of the document).
int elementAround(const std::vector<StructureNode> &nodes, qint64 tagStart)
{
    const auto it = std::lower_bound(nodes.begin(), nodes.end(), tagStart,
                                     [](const StructureNode &node, qint64 value) { return node.start < value; });
    for (int i = int(it - nodes.begin()) - 1; i >= 0; i = nodes[size_t(i)].parent) {
        const StructureNode &node = nodes[size_t(i)];
        if (node.kind == StructureNode::Kind::Element && (node.end > tagStart || !node.closed))
            return i;
    }
    return -1;
}

// The tag the caret is in: the text from its '<' to the caret, or empty if not in a tag.
struct OpenTag
{
    qint64 start = -1;   // offset of '<'
    QByteArray text;     // "<book id=\"b1\" av"
};

OpenTag openTagAt(const CompletionRequest &request)
{
    const qint64 from = std::max<qint64>(0, request.offset - 4096);
    const QByteArray before = request.read(from, request.offset - from);
    bool quoted = false;
    char quote = 0;
    // Scan forward from the last '<' that is not inside a quoted value.
    const qsizetype lt = before.lastIndexOf('<');
    if (lt < 0)
        return {};
    for (qsizetype i = lt; i < before.size(); ++i) {
        const char c = before[i];
        if (quoted) {
            if (c == quote)
                quoted = false;
        } else if (c == '"' || c == '\'') {
            quoted = true;
            quote = c;
        } else if (c == '>') {
            return {};
        }
    }
    return {from + lt, before.mid(lt)};
}

QByteArray elementName(QByteArrayView tag)
{
    const qsizetype start = tag.startsWith("</") ? 2 : 1;
    return tag.sliced(start, nameEnd(tag, start) - start).toByteArray();
}

// Attribute names already in a tag, and whether a value is open: name="partial
struct TagState
{
    QSet<QByteArray> present;
    QByteArray openAttribute; // the attribute whose quoted value the caret is in
    QByteArray typedValue;
    bool afterName = false;   // the caret is after the element name and a blank
    QByteArray prefix;        // a partly typed attribute name
};

TagState tagState(QByteArrayView tag, bool html)
{
    TagState state;
    qsizetype i = nameEnd(tag, 1);
    while (i < tag.size()) {
        const qsizetype start = skipBlanks(tag, i);
        if (start >= tag.size()) {
            state.afterName = start > i;
            return state;
        }
        const qsizetype stop = nameEnd(tag, start);
        if (stop == start)
            return state;
        const QByteArray name = html ? lower(tag.sliced(start, stop - start)) : tag.sliced(start, stop - start).toByteArray();
        if (stop >= tag.size()) {
            if (start > i) {
                state.afterName = true;
                state.prefix = name;
            }
            return state;
        }
        state.present.insert(name);
        qsizetype j = skipBlanks(tag, stop);
        if (j < tag.size() && tag[j] == '=') {
            j = skipBlanks(tag, j + 1);
            if (j < tag.size() && (tag[j] == '"' || tag[j] == '\'')) {
                const qsizetype close = tag.indexOf(tag[j], j + 1);
                if (close < 0) {
                    state.openAttribute = name;
                    state.typedValue = tag.sliced(j + 1).toByteArray();
                    return state;
                }
                j = close + 1;
            } else {
                while (j < tag.size() && !isBlank(tag[j]))
                    ++j;
            }
        }
        i = j;
    }
    return state;
}

// Values of `attribute` on the elements named `element` under `parent` (in order).
QList<QByteArray> siblingValues(const StructureTree &tree, int parent, const QByteArray &element, const QByteArray &attribute,
                                bool html, const std::function<QByteArray(qint64, qint64)> &read,
                                QList<QByteArray> *order = nullptr, int *count = nullptr)
{
    QList<QByteArray> values;
    const auto &nodes = tree.nodes;
    const auto nameOf = [&](const StructureNode &node) {
        const QByteArray bytes = read(node.nameStart, node.nameLength);
        return html ? bytes.toLower() : bytes;
    };
    int budget = XmlFormat::kMaxScannedNodes;
    const auto visit = [&](int child) {
        const StructureNode &sibling = nodes[size_t(child)];
        if (sibling.kind != StructureNode::Kind::Element || nameOf(sibling) != element)
            return;
        if (count)
            ++*count;
        int inner = XmlFormat::kMaxScannedNodes;
        forEachChild(nodes, child, inner, [&](int member) {
            const StructureNode &node = nodes[size_t(member)];
            if (node.kind != StructureNode::Kind::Scalar)
                return;
            const QByteArray name = nameOf(node);
            if (order && !order->contains(name))
                order->append(name);
            if (name != attribute)
                return;
            QByteArray value = read(node.start, node.end - node.start);
            const qsizetype equals = value.indexOf('=');
            value = equals < 0 ? QByteArray() : value.mid(equals + 1).trimmed();
            if (value.startsWith('\''))
                value = '"' + value.mid(1, value.size() - 2) + '"';
            values << value;
        });
    };
    if (parent >= 0) {
        forEachChild(nodes, parent, budget, visit);
    } else {
        for (size_t i = 0; i < nodes.size(); ++i) {
            if (nodes[i].parent < 0)
                visit(int(i));
        }
    }
    return values;
}

} // namespace

int XmlFormat::detect(const QString &fileName, QByteArrayView head) const
{
    const QString suffix = QFileInfo(fileName).suffix().toLower();
    qsizetype start = head.startsWith("\xEF\xBB\xBF") ? 3 : 0;
    start = skipBlanks(head, start);
    const QByteArray begin = lower(head.sliced(start, std::min<qsizetype>(512, head.size() - start)));
    if (m_html) {
        static const QStringList suffixes{QStringLiteral("html"), QStringLiteral("htm"), QStringLiteral("shtml")};
        if (suffixes.contains(suffix))
            return 100;
        if (begin.startsWith("<!doctype html"))
            return 95;
        if (begin.startsWith("<html"))
            return 80;
        return 0;
    }
    static const QStringList suffixes{
        QStringLiteral("xml"),     QStringLiteral("xsd"),   QStringLiteral("xsl"),   QStringLiteral("xslt"),
        QStringLiteral("svg"),     QStringLiteral("xaml"),  QStringLiteral("xhtml"), QStringLiteral("csproj"),
        QStringLiteral("vcxproj"), QStringLiteral("props"), QStringLiteral("targets"), QStringLiteral("plist"),
        QStringLiteral("rss"),     QStringLiteral("atom"),  QStringLiteral("wsdl"),  QStringLiteral("resx"),
        QStringLiteral("kml"),     QStringLiteral("gpx"),   QStringLiteral("nuspec"), QStringLiteral("config")};
    if (suffixes.contains(suffix))
        return 100;
    if (begin.startsWith("<?xml"))
        return 90;
    if (begin.startsWith("<") && begin.size() > 1 && isNameStart(begin[1]) && !begin.startsWith("<html"))
        return 40;
    return 0;
}

std::optional<LinkSpan> XmlFormat::linkAt(QByteArrayView line, qsizetype offset) const
{
    if (!m_html || line.size() > 100000)
        return std::nullopt;
    // Bytes as Latin-1: offsets stay byte offsets (the attribute names are ASCII).
    static const QRegularExpression attribute(QStringLiteral("(?:^|[\\s\"'])(?:href|src)\\s*=\\s*(?:\"([^\"]*)\"|'([^']*)')"),
                                              QRegularExpression::CaseInsensitiveOption);
    const QString text = QString::fromLatin1(line);
    for (QRegularExpressionMatchIterator it = attribute.globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch match = it.next();
        const int group = match.capturedStart(1) >= 0 ? 1 : 2;
        const qsizetype start = match.capturedStart(group);
        const qsizetype length = match.capturedLength(group);
        if (start > offset)
            break;
        if (offset >= start + length)
            continue;
        const QString value = QString::fromUtf8(line.sliced(start, length)).trimmed();
        // Scripts and inline data are no place to go; "#" alone is no anchor.
        if (value.isEmpty() || value == QLatin1String("#") || value.startsWith(QLatin1String("javascript:"), Qt::CaseInsensitive)
            || value.startsWith(QLatin1String("data:"), Qt::CaseInsensitive))
            return std::nullopt;
        return LinkSpan{start, length, value};
    }
    return std::nullopt;
}

SyntaxHighlighter *XmlFormat::createHighlighter() const
{
    return new XmlHighlighter;
}

StructureTree XmlFormat::analyze(QByteArrayView text, const std::atomic_bool &cancelled) const
{
    return Parser(text, m_html, cancelled, options()).run();
}

namespace {

// HTML for the formatted view: which elements flow with the text and which have no end tag.
bool isInlineElement(QByteArrayView name)
{
    static const char *const names[] = {"a", "abbr", "b", "bdi", "bdo", "br", "button", "cite", "code", "data", "dfn", "em",
                                        "font", "i", "img", "input", "kbd", "label", "mark", "q", "s", "samp", "select",
                                        "small", "span", "strike", "strong", "sub", "sup", "svg", "time", "tt", "u", "var",
                                        "wbr", "option", "path", "use"};
    for (const char *n : names)
        if (name == QByteArrayView(n))
            return true;
    return false;
}

bool isVoidElement(QByteArrayView name)
{
    static const char *const names[] = {"area", "base", "col", "embed", "hr", "link", "meta", "param", "source", "track"};
    for (const char *n : names)
        if (name == QByteArrayView(n))
            return true;
    return false;
}

// The rows of one long HTML line: block elements start rows and indent what they hold, text
// and inline elements flow in one row, a short element stays whole (<title>Page</title>). The
// content of <script> and <style> gets a row of its own; the editor lets its language format
// it. <pre> and <textarea> keep their content as it is.
void htmlBreaks(QByteArrayView line, std::vector<LineBreak> &breaks)
{
    enum class Kind { Open, Close, Single, Flow };
    struct Item
    {
        Kind kind;
        qsizetype start;
        qsizetype end;
    };
    std::vector<Item> items;
    const qsizetype n = line.size();
    const auto lower = [](QByteArrayView name) { return name.toByteArray().toLower(); };
    const auto addFlow = [&](qsizetype start, qsizetype end) {
        if (!items.empty() && items.back().kind == Kind::Flow)
            items.back().end = end;
        else
            items.push_back({Kind::Flow, start, end});
    };
    qsizetype i = 0;
    while (i < n) {
        while (i < n && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r'))
            ++i;
        if (i >= n)
            break;
        const bool tag = line[i] == '<' && i + 1 < n
                         && (QChar::isLetter(uchar(line[i + 1])) || line[i + 1] == '/' || line[i + 1] == '!' || line[i + 1] == '?');
        if (!tag) { // text up to the next tag
            qsizetype next = line.indexOf('<', i + 1);
            if (next < 0)
                next = n;
            addFlow(i, next);
            i = next;
            continue;
        }
        if (startsWithAt(line, i, "<!--")) {
            const qsizetype close = line.indexOf("-->", i + 4);
            const qsizetype end = close < 0 ? n : close + 3;
            items.push_back({Kind::Single, i, end});
            i = end;
            continue;
        }
        qsizetype gt = -1;
        for (qsizetype j = i + 1; j < n; ++j) { // the tag's end, outside quotes
            if (line[j] == '"' || line[j] == '\'') {
                const qsizetype close = line.indexOf(line[j], j + 1);
                if (close < 0)
                    break;
                j = close;
            } else if (line[j] == '>') {
                gt = j;
                break;
            }
        }
        if (gt < 0) { // a broken tag: the rest as it is
            addFlow(i, n);
            break;
        }
        const bool closing = line[i + 1] == '/';
        qsizetype nameEnd = i + (closing ? 2 : 1);
        while (nameEnd < gt && (QChar::isLetterOrNumber(uchar(line[nameEnd])) || line[nameEnd] == '-' || line[nameEnd] == ':'))
            ++nameEnd;
        const QByteArray name = lower(line.sliced(i + (closing ? 2 : 1), nameEnd - i - (closing ? 2 : 1)));
        const qsizetype end = gt + 1;
        if (line[i + 1] == '!' || line[i + 1] == '?') { // <!DOCTYPE>, <?xml ?>
            items.push_back({Kind::Single, i, end});
        } else if (isInlineElement(name)) {
            addFlow(i, end);
        } else if (closing) {
            items.push_back({Kind::Close, i, end});
        } else if (isVoidElement(name) || line[gt - 1] == '/') {
            items.push_back({Kind::Single, i, end});
        } else if (name == "script" || name == "style" || name == "pre" || name == "textarea") {
            // Raw content up to the end tag: no tags inside.
            const QByteArray endTag = "</" + name;
            qsizetype close = end;
            for (;; ++close) {
                close = line.indexOf('<', close);
                if (close < 0 || (close + endTag.size() <= n && lower(line.sliced(close, endTag.size())) == endTag))
                    break;
            }
            if (close < 0)
                close = n;
            qsizetype content = end;
            while (content < close && (line[content] == ' ' || line[content] == '\t'))
                ++content;
            if (name == "pre" || name == "textarea" || content >= close) { // kept whole
                const qsizetype closeEnd = close < n ? std::max(close, line.indexOf('>', close) + 1) : n;
                items.push_back({Kind::Single, i, closeEnd > close ? closeEnd : n});
                i = closeEnd > close ? closeEnd : n;
                continue;
            }
            items.push_back({Kind::Open, i, end});
            items.push_back({Kind::Single, content, close}); // the script or style itself
            i = close;
            continue;
        } else {
            items.push_back({Kind::Open, i, end});
        }
        i = end;
    }
    if (items.size() < 3)
        return;
    int depth = 0;
    const auto add = [&](qsizetype offset) {
        qsizetype before = 0;
        while (before < offset && (line[before] == ' ' || line[before] == '\t'))
            ++before;
        if (before < offset)
            breaks.push_back({offset, std::max(0, depth)});
    };
    for (size_t k = 0; k < items.size(); ++k) {
        const Item &item = items[k];
        // A short element stays in one row: <title>Page</title>, <li>item</li>, <div></div>.
        if (item.kind == Kind::Open) {
            size_t last = k + 1;
            if (last < items.size() && items[last].kind == Kind::Flow)
                ++last;
            if (last < items.size() && items[last].kind == Kind::Close && items[last].end - item.start <= 100) {
                add(item.start);
                k = last;
                continue;
            }
        }
        if (item.kind == Kind::Close)
            --depth;
        add(item.start);
        if (item.kind == Kind::Open)
            ++depth;
    }
}

} // namespace

void XmlFormat::formatLine(QByteArrayView line, const std::vector<Token> &tokens, std::vector<LineBreak> &breaks) const
{
    Q_UNUSED(tokens);
    if (m_html) {
        if (line.size() >= 100) // a long line: written on one line or minified
            htmlBreaks(line, breaks);
        return;
    }
    if (line.size() < 80)
        return;
    int depth = 0;
    qsizetype previousEnd = -1;
    bool previousStart = false; // the tag before was a start tag
    int tags = 0;
    std::vector<LineBreak> found;
    for (qsizetype i = line.indexOf('<'); i >= 0 && i < line.size(); i = line.indexOf('<', i + 1)) {
        qsizetype gt = -1;
        for (qsizetype j = i + 1; j < line.size(); ++j) { // the tag's end, outside quotes
            if (line[j] == '"' || line[j] == '\'') {
                const qsizetype close = line.indexOf(line[j], j + 1);
                if (close < 0)
                    break;
                j = close;
            } else if (line[j] == '>') {
                gt = j;
                break;
            }
        }
        if (gt < 0)
            break;
        const bool end = startsWithAt(line, i, "</");
        const bool other = startsWithAt(line, i, "<!") || startsWithAt(line, i, "<?");
        const bool self = line[gt - 1] == '/';
        if (end)
            --depth;
        // Text between two tags (mixed content) keeps them in one row; so does an end tag
        // right after its start tag (<a></a>, <title>text</title>).
        const bool textBefore = previousEnd >= 0 && skipBlanks(line, previousEnd) < i;
        const bool keepTogether = end && previousStart;
        if (previousEnd >= 0 && !textBefore && !keepTogether)
            found.push_back({i, std::max(0, depth)});
        previousStart = !end && !other && !self;
        if (previousStart)
            ++depth;
        previousEnd = gt + 1;
        ++tags;
        i = gt;
    }
    if (tags >= 3)
        breaks = std::move(found);
}

std::optional<TypingAction> XmlFormat::typed(char32_t character, const TypingContext &context) const
{
    const QByteArrayView before = context.before;
    const QByteArrayView after = context.after;
    const char next = after.isEmpty() ? 0 : after.front();
    // The tag the caret is in (on this line).
    const qsizetype lt = before.lastIndexOf('<');
    const bool inTag = lt >= 0 && before.lastIndexOf('>') < lt;
    int quotes = 0;
    if (inTag) {
        for (qsizetype i = lt; i < before.size(); ++i)
            quotes += before[i] == '"' ? 1 : 0;
    }
    const bool inValue = quotes % 2 == 1;

    if ((character == U'"' || character == U'\'') && next == char(character) && inValue)
        return TypingAction{QByteArray(1, char(character)), -1, 1, 0}; // the closing quote is there
    if (!inTag || inValue)
        return std::nullopt;
    const QByteArrayView tag = before.sliced(lt);
    if (character == U'=' && !before.isEmpty() && isNameChar(before.back()) && next != '"' && next != '\'')
        return TypingAction{"=\"\"", 2, 0, 0};
    if ((character == U'"' || character == U'\'') && before.endsWith('='))
        return TypingAction{QByteArray(2, char(character)), 1, 0, 0};
    if (character == U'>') {
        if (tag.startsWith("</") || tag.startsWith("<!") || tag.startsWith("<?") || before.endsWith('/'))
            return std::nullopt;
        const QByteArray name = elementName(tag);
        if (name.isEmpty() || (m_html && isVoid(name.toLower())))
            return std::nullopt;
        if (after.startsWith("</" + name))
            return std::nullopt;
        return TypingAction{"></" + name + '>', 1, 0, 0};
    }
    return std::nullopt;
}

std::optional<TypingAction> XmlFormat::newline(const TypingContext &context) const
{
    const QByteArrayView before = context.before;
    const QByteArray lineEnding = context.lineEnding.toByteArray();
    QByteArray leading; // the line's indentation
    for (const char c : before) {
        if (c != ' ' && c != '\t')
            break;
        leading += c;
    }
    const QByteArray unit = context.indentUnit.toByteArray();
    // After a start tag that is not closed on this line: one level deeper.
    const qsizetype lt = before.lastIndexOf('<');
    const bool startTagBefore = before.endsWith('>') && lt >= 0 && !before.sliced(lt).startsWith("</")
                                && !before.sliced(lt).startsWith("<!") && !before.sliced(lt).startsWith("<?")
                                && !before.endsWith("/>") && !(m_html && isVoid(elementName(before.sliced(lt)).toLower()));
    if (startTagBefore && context.after.startsWith("</")) // <a>|</a>
        return TypingAction{lineEnding + leading + unit + lineEnding + leading, lineEnding.size() + leading.size() + unit.size(), 0, 0};
    if (startTagBefore)
        return TypingAction{lineEnding + leading + unit, -1, 0, 0};
    return TypingAction{lineEnding + leading, -1, 0, 0};
}

std::optional<TypingAction> XmlFormat::backspace(const TypingContext &context) const
{
    if ((context.before.endsWith('"') && context.after.startsWith('"'))
        || (context.before.endsWith('\'') && context.after.startsWith('\'')))
        return TypingAction{QByteArray(), -1, 1, 1};
    return std::nullopt;
}

CompletionResult XmlFormat::completeWith(const CompletionRequest &request, const CompletionHints *hints) const
{
    CompletionResult result;
    if (!request.tree)
        return result;
    const OpenTag tag = openTagAt(request);
    if (tag.start < 0)
        return result;
    const auto &nodes = request.tree->nodes;
    const auto read = request.read;
    const bool asked = request.typed == 0;
    const auto nameOf = [&](const StructureNode &node) {
        const QByteArray bytes = read(node.nameStart, node.nameLength);
        return m_html ? bytes.toLower() : bytes;
    };
    // The element the tag is in (the tag itself has no node until its '>').
    const int parent = elementAround(nodes, tag.start);
    const auto typedOk = [&](const QByteArray &prefix) {
        return asked || (!prefix.isEmpty() && request.typed < 128 && isNameChar(char(request.typed)));
    };

    // ---- </: the end tag of the open element
    if (tag.text.startsWith("</")) {
        const QByteArray prefix = tag.text.mid(2);
        if (parent < 0 || !(asked || request.typed == U'/' || typedOk(prefix)))
            return result;
        const QByteArray name = read(nodes[size_t(parent)].nameStart, nodes[size_t(parent)].nameLength);
        if (!name.toLower().startsWith(prefix.toLower()))
            return result;
        CompletionItem item;
        item.label = QStringLiteral("</%1>").arg(QString::fromUtf8(name));
        item.text = name + (request.after.startsWith('>') ? "" : ">");
        result.items.push_back(item);
        result.replaceBefore = prefix.size();
        return result;
    }
    if (tag.text.startsWith("<!") || tag.text.startsWith("<?"))
        return result;

    const QByteArray element = m_html ? elementName(tag.text).toLower() : elementName(tag.text);
    // ---- <na: element names
    if (tag.text.size() == element.size() + 1) {
        const QByteArray prefix = tag.text.mid(1);
        if (!typedOk(prefix) && request.typed != U'<')
            return result;
        std::map<QByteArray, std::pair<int, int>> names; // name -> (children of this parent, elsewhere)
        // The schema's elements, with their documentation.
        const std::vector<CompletionHint> elementHints = hints ? (*hints)(parent, QString()) : std::vector<CompletionHint>();
        std::map<QByteArray, const CompletionHint *> hinted;
        for (const CompletionHint &hint : elementHints) {
            hinted[hint.text.toUtf8()] = &hint;
            names[hint.text.toUtf8()];
        }
        int budget = kMaxScannedNodes;
        if (parent >= 0) {
            forEachChild(nodes, parent, budget, [&](int child) {
                if (nodes[size_t(child)].kind == StructureNode::Kind::Element)
                    ++names[nameOf(nodes[size_t(child)])].first;
            });
        }
        budget = kMaxScannedNodes;
        for (size_t i = 0; i < nodes.size() && budget > 0; ++i, --budget) {
            if (nodes[i].kind == StructureNode::Kind::Element)
                ++names[nameOf(nodes[i])].second;
        }
        if (m_html) {
            for (const QByteArray &name : htmlElements())
                names[name];
        }
        struct Candidate
        {
            QByteArray name;
            std::pair<int, int> counts;
            bool startsWith;
            const CompletionHint *hint;
        };
        std::vector<Candidate> candidates;
        const QByteArray lowered = prefix.toLower();
        for (const auto &[name, counts] : names) {
            if (name.isEmpty() || name == prefix || (!lowered.isEmpty() && !name.toLower().contains(lowered)))
                continue;
            const auto hint = hinted.find(name);
            candidates.push_back({name, counts, name.toLower().startsWith(lowered), hint == hinted.end() ? nullptr : hint->second});
        }
        std::sort(candidates.begin(), candidates.end(), [](const Candidate &a, const Candidate &b) {
            if (a.startsWith != b.startsWith)
                return a.startsWith;
            if ((a.hint != nullptr) != (b.hint != nullptr)) // the schema's elements first, required ones at the top
                return a.hint != nullptr;
            if (a.hint && a.hint->preferred != b.hint->preferred)
                return a.hint->preferred;
            if (a.counts.first != b.counts.first)
                return a.counts.first > b.counts.first;
            if (a.counts.second != b.counts.second)
                return a.counts.second > b.counts.second;
            return a.name < b.name;
        });
        if (candidates.size() > 50)
            candidates.resize(50);
        for (const Candidate &candidate : candidates) {
            CompletionItem item;
            item.label = QString::fromUtf8(candidate.name);
            item.detail = candidate.hint                ? candidate.hint->detail
                          : candidate.counts.first > 0 ? QCoreApplication::translate("wplus::XmlFormat", "%n time(s) here", nullptr,
                                                                                   candidate.counts.first)
                          : candidate.counts.second > 0 ? QCoreApplication::translate("wplus::XmlFormat", "in this file")
                                                        : QString();
            item.text = candidate.name;
            result.items.push_back(item);
        }
        result.replaceBefore = prefix.size();
        return result;
    }

    // ---- <book |: attribute names
    const TagState state = tagState(tag.text, m_html);
    // ---- <book kind="|": the values the schema allows
    if (hints && !state.openAttribute.isEmpty()) {
        const QString typed = QString::fromUtf8(state.typedValue).toLower();
        const QString key = QLatin1Char('<') + QString::fromUtf8(element) + QLatin1Char(' ') + QString::fromUtf8(state.openAttribute);
        for (const CompletionHint &hint : (*hints)(parent, key)) {
            if (!typed.isEmpty() && !hint.text.toLower().startsWith(typed))
                continue;
            CompletionItem item;
            item.label = hint.text;
            item.detail = hint.detail;
            item.text = hint.text.toUtf8().replace('&', "&amp;").replace('<', "&lt;").replace('"', "&quot;");
            result.items.push_back(item);
        }
        result.replaceBefore = state.typedValue.size();
        return result;
    }
    if (!state.openAttribute.isEmpty() || !state.afterName || !typedOk(state.prefix))
        return result;
    std::map<QByteArray, std::pair<int, int>> attributes; // name -> (elements with this name that have it, order)
    int order = 0;
    // The schema's attributes of this element, required ones first.
    const std::vector<CompletionHint> attributeHints =
        hints ? (*hints)(parent, QLatin1Char('<') + QString::fromUtf8(element)) : std::vector<CompletionHint>();
    std::map<QByteArray, const CompletionHint *> hintedAttributes;
    for (const CompletionHint &hint : attributeHints) {
        hintedAttributes[hint.text.toUtf8()] = &hint;
        attributes[hint.text.toUtf8()];
    }
    int budget = kMaxScannedNodes;
    int elements = 0;
    for (size_t i = 0; i < nodes.size() && budget > 0; ++i, --budget) {
        if (nodes[i].kind != StructureNode::Kind::Element || nameOf(nodes[i]) != element || nodes[i].start == tag.start)
            continue;
        ++elements;
        int inner = kMaxScannedNodes;
        forEachChild(nodes, int(i), inner, [&](int member) {
            if (nodes[size_t(member)].kind != StructureNode::Kind::Scalar)
                return;
            auto &entry = attributes[nameOf(nodes[size_t(member)])];
            if (entry.first++ == 0)
                entry.second = order++;
        });
    }
    if (m_html) {
        for (const QByteArray &name : htmlAttributes(element)) {
            auto &entry = attributes[name];
            if (entry.first == 0)
                entry.second = 1000 + order++;
        }
    }
    std::vector<std::pair<QByteArray, std::pair<int, int>>> candidates;
    const QByteArray lowered = state.prefix.toLower();
    for (const auto &[name, info] : attributes) {
        if (state.present.contains(name) || name == state.prefix || (!lowered.isEmpty() && !name.toLower().startsWith(lowered)))
            continue;
        candidates.emplace_back(name, info);
    }
    const auto hintOf = [&](const QByteArray &name) -> const CompletionHint * {
        const auto it = hintedAttributes.find(name);
        return it == hintedAttributes.end() ? nullptr : it->second;
    };
    std::sort(candidates.begin(), candidates.end(), [&](const auto &a, const auto &b) {
        const CompletionHint *ha = hintOf(a.first);
        const CompletionHint *hb = hintOf(b.first);
        if ((ha && ha->preferred) != (hb && hb->preferred)) // required attributes first
            return ha && ha->preferred;
        if (a.second.first != b.second.first)
            return a.second.first > b.second.first;
        if ((ha != nullptr) != (hb != nullptr))
            return ha != nullptr;
        return a.second.second < b.second.second;
    });
    for (const auto &[name, info] : candidates) {
        CompletionItem item;
        item.label = QString::fromUtf8(name);
        const CompletionHint *hint = hintOf(name);
        item.detail = hint && !hint->detail.isEmpty() ? hint->detail
                      : info.first > 0 ? QCoreApplication::translate("wplus::XmlFormat", "on %1 of %2 <%3>")
                                           .arg(info.first)
                                           .arg(elements)
                                           .arg(QString::fromUtf8(element))
                                     : QString();
        const bool hasValue = request.after.startsWith('=');
        item.text = name + (hasValue ? "" : "=\"\"");
        if (!hasValue)
            item.caret = name.size() + 2;
        result.items.push_back(item);
    }
    result.replaceBefore = state.prefix.size();
    return result;
}


namespace {

// The hint for a partly typed name: required ones first, then in the schema's order.
const CompletionHint *bestHint(const std::vector<CompletionHint> &hints, const QString &typed, const QSet<QString> &present)
{
    const CompletionHint *best = nullptr;
    for (const CompletionHint &hint : hints) {
        if (present.contains(hint.text) || !hint.text.startsWith(typed) || hint.text.size() <= typed.size())
            continue;
        if (!best || (hint.preferred && !best->preferred))
            best = &hint;
    }
    return best;
}

// The first required one that is not there yet.
const CompletionHint *firstRequired(const std::vector<CompletionHint> &hints, const QSet<QString> &present)
{
    for (const CompletionHint &hint : hints)
        if (hint.preferred && !present.contains(hint.text))
            return &hint;
    return nullptr;
}

} // namespace

std::optional<InlineSuggestion> XmlFormat::suggestWithHints(const CompletionRequest &request, const CompletionHints &hints) const
{
    if (!request.tree)
        return std::nullopt;
    const auto &nodes = request.tree->nodes;
    const char next = request.after.isEmpty() ? 0 : request.after.front();
    const OpenTag tag = openTagAt(request);
    if (tag.start >= 0) {
        if (tag.text.startsWith("</") || tag.text.startsWith("<!") || tag.text.startsWith("<?"))
            return std::nullopt;
        const int parent = elementAround(nodes, tag.start);
        const QByteArray element = elementName(tag.text);
        // "<boo|": the element's name from the schema.
        if (tag.text.size() == element.size() + 1) {
            if (element.isEmpty())
                return std::nullopt;
            // Kept in a variable: bestHint() points into the list (bug 2026-11-19).
            const std::vector<CompletionHint> names = hints(parent, QString());
            if (const CompletionHint *hint = bestHint(names, QString::fromUtf8(element), {}))
                return InlineSuggestion{hint->text.mid(element.size()).toUtf8(), 0};
            return std::nullopt;
        }
        const TagState state = tagState(tag.text, false);
        QSet<QString> present;
        for (const QByteArray &name : state.present)
            present.insert(QString::fromUtf8(name));
        // name="|": the only allowed value, or a partly typed one completed.
        if (!state.openAttribute.isEmpty()) {
            if (next != '"' && next != '\'')
                return std::nullopt;
            const std::vector<CompletionHint> values =
                hints(parent, QLatin1Char('<') + QString::fromUtf8(element) + QLatin1Char(' ') + QString::fromUtf8(state.openAttribute));
            const QString typed = QString::fromUtf8(state.typedValue);
            if (typed.isEmpty() && values.size() == 1)
                return InlineSuggestion{values.front().text.toUtf8(), 0};
            if (!typed.isEmpty())
                if (const CompletionHint *hint = bestHint(values, typed, {}))
                    return InlineSuggestion{hint->text.mid(typed.size()).toUtf8(), 0};
            return std::nullopt;
        }
        if (!state.afterName)
            return std::nullopt;
        // <book | : the next required attribute; <book ki| : its name completed. The caret goes into the quotes.
        const std::vector<CompletionHint> attributes = hints(parent, QLatin1Char('<') + QString::fromUtf8(element));
        const QString typed = QString::fromUtf8(state.prefix);
        const CompletionHint *hint = typed.isEmpty() ? (tag.text.endsWith(' ') ? firstRequired(attributes, present) : nullptr)
                                                     : bestHint(attributes, typed, present);
        if (!hint)
            return std::nullopt;
        const QByteArray rest = hint->text.mid(typed.size()).toUtf8();
        return InlineSuggestion{rest + "=\"\"", 0, rest.size() + 2};
    }
    // An empty line inside an element: the next required child that is missing.
    if (!request.before.trimmed().isEmpty())
        return std::nullopt;
    qsizetype lineEnd = request.after.indexOf('\n');
    if (lineEnd < 0)
        lineEnd = request.after.size();
    if (!request.after.first(lineEnd).trimmed().isEmpty())
        return std::nullopt;
    const int parent = elementAround(nodes, request.offset);
    if (parent < 0)
        return std::nullopt;
    QSet<QString> present;
    for (size_t i = size_t(parent) + 1; i < nodes.size() && nodes[i].start < nodes[size_t(parent)].end; ++i) {
        if (nodes[i].parent == parent && nodes[i].kind == StructureNode::Kind::Element && nodes[i].nameStart >= 0)
            present.insert(QString::fromUtf8(request.read(nodes[i].nameStart, nodes[i].nameLength)));
    }
    const std::vector<CompletionHint> children = hints(parent, QString()); // firstRequired() points into it
    const CompletionHint *hint = firstRequired(children, present);
    if (!hint)
        return std::nullopt;
    const QByteArray name = hint->text.toUtf8();
    return InlineSuggestion{"<" + name + "></" + name + ">", 0, name.size() + 2};
}

std::optional<InlineSuggestion> XmlFormat::suggestInline(const CompletionRequest &request) const
{
    if (!request.tree)
        return std::nullopt;
    const OpenTag tag = openTagAt(request);
    if (tag.start < 0 || tag.text.startsWith("</") || tag.text.startsWith("<!") || tag.text.startsWith("<?"))
        return std::nullopt;
    const char next = request.after.isEmpty() ? 0 : request.after.front();
    const auto &nodes = request.tree->nodes;
    const int parent = elementAround(nodes, tag.start);
    const QByteArray element = m_html ? elementName(tag.text).toLower() : elementName(tag.text);
    if (element.isEmpty() || tag.text.size() == element.size() + 1)
        return std::nullopt;
    const TagState state = tagState(tag.text, m_html);

    // Inside a value: name="b|" -> the rest of the predicted value.
    if (!state.openAttribute.isEmpty()) {
        if (next != '"' && next != '\'')
            return std::nullopt;
        const QByteArray predicted = JsonFormat::predictNext(
            siblingValues(*request.tree, parent, element, state.openAttribute, m_html, request.read));
        if (predicted.size() < 2 || !predicted.startsWith('"'))
            return std::nullopt;
        const QByteArray inner = predicted.mid(1, predicted.size() - 2);
        if (inner.startsWith(state.typedValue) && inner.size() > state.typedValue.size())
            return InlineSuggestion{inner.mid(state.typedValue.size()), 0};
        return std::nullopt;
    }
    // After the name or a value: the next attribute the elements before have.
    if (!state.prefix.isEmpty() || !(next == 0 || next == '\n' || next == '\r' || next == '>' || next == '/'))
        return std::nullopt;
    QList<QByteArray> order;
    int count = 0;
    siblingValues(*request.tree, parent, element, QByteArray(), m_html, request.read, &order, &count);
    if (count == 0)
        return std::nullopt;
    for (const QByteArray &attribute : order) {
        if (state.present.contains(attribute))
            continue;
        const QList<QByteArray> values = siblingValues(*request.tree, parent, element, attribute, m_html, request.read);
        if (values.size() * 2 < count)
            continue; // only attributes most of them have
        QByteArray value = JsonFormat::predictNext(values.mid(std::max<qsizetype>(0, values.size() - 50)));
        if (value.isEmpty() || !value.startsWith('"'))
            value = "\"\"";
        const QByteArray space = tag.text.endsWith(' ') ? "" : " ";
        return InlineSuggestion{space + attribute + '=' + value, 0};
    }
    return std::nullopt;
}

QString XmlFormat::path(const StructureTree &tree, int node, const std::function<QByteArray(qint64, qint64)> &read) const
{
    const auto &nodes = tree.nodes;
    const auto nameOf = [&](const StructureNode &n) { return QString::fromUtf8(read(n.nameStart, n.nameLength)); };
    QString attribute;
    if (nodes[size_t(node)].kind == StructureNode::Kind::Scalar) {
        attribute = QStringLiteral("/@") + nameOf(nodes[size_t(node)]);
        node = nodes[size_t(node)].parent;
    }
    QStringList parts;
    for (int i = node; i >= 0; i = nodes[size_t(i)].parent) {
        const StructureNode &element = nodes[size_t(i)];
        const QString name = nameOf(element);
        // The position among the siblings with the same name (XPath counts from 1).
        int position = 0;
        int same = 0;
        int budget = kMaxScannedNodes;
        const auto count = [&](int sibling) {
            if (nodes[size_t(sibling)].kind != StructureNode::Kind::Element || nameOf(nodes[size_t(sibling)]) != name)
                return;
            ++same;
            if (sibling <= i)
                position = same;
        };
        if (element.parent >= 0) {
            forEachChild(nodes, element.parent, budget, count);
        } else {
            for (size_t k = 0; k < nodes.size() && budget-- > 0; ++k) {
                if (nodes[k].parent < 0)
                    count(int(k));
            }
        }
        parts.prepend(same > 1 ? QStringLiteral("%1[%2]").arg(name).arg(position) : name);
    }
    return QLatin1Char('/') + parts.join(QLatin1Char('/')) + attribute;
}

XmlPlugin::XmlPlugin()
    : m_xml(false)
    , m_html(true)
{
}

QString XmlPlugin::name() const
{
    return tr("XML and HTML");
}

// ---------------------------------------------------------------- scripts and styles

QStringList HtmlEmbedding::embeddedLanguages() const
{
    return {QStringLiteral("javascript"), QStringLiteral("css"), QStringLiteral("json"), QStringLiteral("typescript")};
}

std::vector<EmbeddedRange> HtmlEmbedding::embeddedRanges(QByteArrayView text, const std::atomic_bool &cancelled) const
{
    std::vector<EmbeddedRange> ranges;
    const QByteArray lower = text.toByteArray().toLower();
    static const QRegularExpression typeAttribute(QStringLiteral("\\btype\\s*=\\s*[\"']?([^\"'\\s>]*)"),
                                                  QRegularExpression::CaseInsensitiveOption);
    // style="..." is CSS, onclick="..." and href="javascript:..." are JavaScript.
    static const QRegularExpression codeAttribute(
        QStringLiteral("\\s(style|on[a-z]+|href|src|action)\\s*=\\s*(?:\"([^\"]*)\"|'([^']*)')"), QRegularExpression::CaseInsensitiveOption);
    const auto attributes = [&](qsizetype from, qsizetype to) {
        const QString tag = QString::fromLatin1(lower.sliced(from, to - from)); // offsets stay bytes (Latin-1)
        QRegularExpressionMatchIterator it = codeAttribute.globalMatch(tag);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            const int group = m.capturedStart(2) >= 0 ? 2 : 3;
            qsizetype valueStart = from + m.capturedStart(group);
            const qsizetype valueEnd = valueStart + m.capturedLength(group);
            const QString name = m.captured(1);
            QString language;
            if (name == QLatin1String("style")) {
                language = QStringLiteral("css");
            } else if (name.startsWith(QLatin1String("on"))) {
                language = QStringLiteral("javascript");
            } else if (m.captured(group).trimmed().startsWith(QLatin1String("javascript:"))) {
                valueStart += m.captured(group).indexOf(QLatin1Char(':')) + 1;
                language = QStringLiteral("javascript");
            }
            if (!language.isEmpty() && valueEnd > valueStart)
                ranges.push_back({valueStart, valueEnd, language});
        }
    };
    for (qsizetype at = lower.indexOf('<'); at >= 0 && !cancelled; at = lower.indexOf('<', at + 1)) {
        if (lower.sliced(at).startsWith("<!--")) { // comments hold no code
            const qsizetype close = lower.indexOf("-->", at + 4);
            if (close < 0)
                break;
            at = close + 2;
            continue;
        }
        if (at + 1 >= lower.size() || !QChar(lower[at + 1]).isLetter())
            continue;
        const bool script = lower.sliced(at).startsWith("<script");
        const bool style = !script && lower.sliced(at).startsWith("<style");
        qsizetype nameEnd = at + 1;
        while (nameEnd < lower.size() && (QChar(lower[nameEnd]).isLetterOrNumber() || lower[nameEnd] == '-' || lower[nameEnd] == ':'))
            ++nameEnd;
        // The end of the start tag (quotes may hold ">").
        qsizetype gt = nameEnd;
        char quote = 0;
        for (; gt < lower.size(); ++gt) {
            const char c = lower[gt];
            if (quote) {
                if (c == quote)
                    quote = 0;
            } else if (c == '"' || c == '\'') {
                quote = c;
            } else if (c == '>' || c == '<') {
                break;
            }
        }
        if (gt >= lower.size())
            break;
        attributes(nameEnd, gt);
        if (lower[gt] == '<') { // an unfinished tag: go on at the next one
            at = gt - 1;
            continue;
        }
        const bool tagNameEnds = nameEnd == at + (script ? 7 : 6);
        if (!(script || style) || !tagNameEnds || lower[gt - 1] == '/') {
            at = gt;
            continue;
        }
        const QByteArray close = script ? "</script" : "</style";
        qsizetype end = lower.indexOf(close, gt + 1);
        if (end < 0)
            end = lower.size();
        // Which language: <script type="..."> decides; unknown types (templates) stay text.
        QString language = script ? QStringLiteral("javascript") : QStringLiteral("css");
        const QRegularExpressionMatch type = typeAttribute.match(QString::fromUtf8(text.sliced(nameEnd, gt - nameEnd)));
        if (type.hasMatch() && !type.captured(1).isEmpty()) {
            const QString value = type.captured(1).toLower();
            if (script) {
                if (value.contains(QLatin1String("json")) || value == QLatin1String("importmap") || value == QLatin1String("speculationrules"))
                    language = QStringLiteral("json");
                else if (value.contains(QLatin1String("typescript")))
                    language = QStringLiteral("typescript");
                else if (!(value.contains(QLatin1String("javascript")) || value.contains(QLatin1String("ecmascript"))
                           || value == QLatin1String("module") || value.contains(QLatin1String("babel")) || value.contains(QLatin1String("jsx"))))
                    language.clear();
            } else if (value != QLatin1String("text/css")) {
                language.clear();
            }
        }
        if (!language.isEmpty() && end > gt + 1)
            ranges.push_back({gt + 1, end, language});
        at = end;
    }
    std::sort(ranges.begin(), ranges.end(), [](const EmbeddedRange &a, const EmbeddedRange &b) { return a.start < b.start; });
    return ranges;
}

QString XmlPlugin::description() const
{
    return tr("Highlighting, error markers, structure and completion for XML and HTML files.");
}

void XmlPlugin::initialize(PluginHost &host)
{
    m_host = &host;
    XmlFormat::Options options;
    options.strictHtml = host.value(QStringLiteral("strictHtml"), options.strictHtml).toBool();
    options.warnDuplicateIds = host.value(QStringLiteral("warnDuplicateIds"), options.warnDuplicateIds).toBool();
    m_xml.setOptions(options);
    m_html.setOptions(options);
    host.addFormat(&m_xml);
    host.addFormat(&m_html);
}

void XmlPlugin::shutdown()
{
    if (m_host) {
        m_host->removeFormat(&m_xml);
        m_host->removeFormat(&m_html);
    }
}

void XmlPlugin::setOptions(const XmlFormat::Options &options)
{
    if (options == m_xml.options())
        return;
    m_xml.setOptions(options);
    m_html.setOptions(options);
    if (!m_host)
        return;
    m_host->setValue(QStringLiteral("strictHtml"), options.strictHtml);
    m_host->setValue(QStringLiteral("warnDuplicateIds"), options.warnDuplicateIds);
    for (XmlFormat *format : {&m_xml, &m_html}) { // open documents are analyzed again
        m_host->removeFormat(format);
        m_host->addFormat(format);
    }
}

// Preferences > Plugins > XML and HTML.
PluginSettingsPage *XmlPlugin::createSettingsPage(QWidget *parent)
{
    auto *page = new SimpleSettingsPage(parent);
    const XmlFormat::Options options = m_xml.options();
    auto *strict = new QCheckBox(tr("HTML: every element needs its end tag (checked as in XHTML)"), page);
    strict->setObjectName(QStringLiteral("xmlStrictHtml"));
    strict->setChecked(options.strictHtml);
    auto *ids = new QCheckBox(tr("Warn about an id used twice in the document"), page);
    ids->setObjectName(QStringLiteral("xmlWarnDuplicateIds"));
    ids->setChecked(options.warnDuplicateIds);
    auto *note = new QLabel(tr("HTML lets some elements end by themselves (<p>, <li>, <td> ...); with the strict check "
                               "their missing end tags are marked."),
                            page);
    note->setWordWrap(true);
    auto *layout = new QVBoxLayout(page);
    for (QWidget *widget : std::initializer_list<QWidget *>{strict, ids, note})
        layout->addWidget(widget);
    layout->addStretch();
    page->onApply([this, strict, ids] { setOptions({strict->isChecked(), ids->isChecked()}); });
    return page;
}

} // namespace wplus
