#include "IniPlugin.h"
#include "SimpleSettingsPage.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QVBoxLayout>

#include <atomic>

#include "JsonPlugin.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QMap>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <map>

namespace wplus {

namespace {

QString message(const char *text)
{
    return QCoreApplication::translate("wplus::IniFormat", text);
}

bool isBlank(char c)
{
    return c == ' ' || c == '\t';
}

qsizetype skipBlanks(QByteArrayView line, qsizetype i)
{
    while (i < line.size() && isBlank(line[i]))
        ++i;
    return i;
}

qsizetype trimEnd(QByteArrayView line, qsizetype end)
{
    while (end > 0 && (isBlank(line[end - 1]) || line[end - 1] == '\r'))
        --end;
    return end;
}

// The options (one INI format per program): read by highlighters and analyses on any thread.
std::atomic_int g_comments = int(IniFormat::Comments::Both);
std::atomic_bool g_reportDuplicates = true;

bool isComment(char c)
{
    switch (IniFormat::Comments(g_comments.load(std::memory_order_relaxed))) {
    case IniFormat::Comments::Semicolon: return c == ';';
    case IniFormat::Comments::Hash: return c == '#';
    case IniFormat::Comments::Both: break;
    }
    return c == ';' || c == '#';
}

// key = value or key: value; the separator, or -1.
qsizetype separatorIn(QByteArrayView line, qsizetype from)
{
    const qsizetype equals = line.indexOf('=', from);
    if (equals >= 0)
        return equals;
    return line.indexOf(':', from);
}

TokenKind valueKind(QByteArrayView value)
{
    static const QRegularExpression number(QStringLiteral("^[-+]?(\\d+(\\.\\d*)?|\\.\\d+)([eE][-+]?\\d+)?$"));
    const QByteArray lower = value.toByteArray().toLower();
    if (lower == "true" || lower == "false" || lower == "yes" || lower == "no" || lower == "on" || lower == "off")
        return TokenKind::Boolean;
    if (number.match(QString::fromLatin1(value.toByteArray())).hasMatch())
        return TokenKind::Number;
    return TokenKind::String;
}

class IniHighlighter : public SyntaxHighlighter
{
public:
    void highlightLine(QByteArrayView line, std::vector<Token> &tokens) const override
    {
        const qsizetype start = skipBlanks(line, 0);
        const qsizetype end = trimEnd(line, line.size());
        if (start >= end)
            return;
        if (isComment(line[start])) {
            tokens.push_back({start, end - start, TokenKind::Comment});
            return;
        }
        if (line[start] == '[') {
            const qsizetype close = line.indexOf(']', start);
            tokens.push_back({start, 1, TokenKind::Bracket});
            const qsizetype nameEnd = close < 0 ? end : close;
            if (nameEnd > start + 1)
                tokens.push_back({start + 1, nameEnd - start - 1, TokenKind::Section});
            if (close >= 0) {
                tokens.push_back({close, 1, TokenKind::Bracket});
                const qsizetype rest = skipBlanks(line, close + 1);
                if (rest < end && isComment(line[rest]))
                    tokens.push_back({rest, end - rest, TokenKind::Comment});
                else if (rest < end)
                    tokens.push_back({rest, end - rest, TokenKind::Invalid});
            }
            return;
        }
        const qsizetype separator = separatorIn(line, start);
        if (separator < 0) {
            tokens.push_back({start, end - start, TokenKind::Invalid});
            return;
        }
        const qsizetype keyEnd = trimEnd(line, separator);
        if (keyEnd > start)
            tokens.push_back({start, keyEnd - start, TokenKind::Key});
        tokens.push_back({separator, 1, TokenKind::Punctuation});
        const qsizetype value = skipBlanks(line, separator + 1);
        if (value < end)
            tokens.push_back({value, end - value, valueKind(line.sliced(value, end - value))});
    }
};

} // namespace

int IniFormat::detect(const QString &fileName, QByteArrayView head) const
{
    static const QStringList iniSuffixes{QStringLiteral("ini"), QStringLiteral("inf"), QStringLiteral("desktop"),
                                         QStringLiteral("properties"), QStringLiteral("editorconfig"),
                                         QStringLiteral("gitconfig")};
    const QString suffix = QFileInfo(fileName).suffix().toLower();
    if (iniSuffixes.contains(suffix))
        return 100;
    static const QStringList sniffed{QString(), QStringLiteral("conf"), QStringLiteral("cfg"), QStringLiteral("config"),
                                     QStringLiteral("cnf")};
    if (!sniffed.contains(suffix))
        return 0;
    // The first line that is not blank or a comment.
    for (qsizetype lineStart = head.startsWith("\xEF\xBB\xBF") ? 3 : 0; lineStart < head.size();) {
        qsizetype lineEnd = head.indexOf('\n', lineStart);
        if (lineEnd < 0)
            lineEnd = head.size();
        const QByteArrayView line = head.sliced(lineStart, lineEnd - lineStart);
        const qsizetype start = skipBlanks(line, 0);
        const qsizetype end = trimEnd(line, line.size());
        lineStart = lineEnd + 1;
        if (start >= end || isComment(line[start]))
            continue;
        // A section name has a letter and no commas or quotes, unlike a JSON array such as [1, 2].
        static const QRegularExpression section(QStringLiteral("^\\[[^\\]\\[{}\",]*[A-Za-z_][^\\]\\[{}\",]*\\]$"));
        static const QRegularExpression keyValue(QStringLiteral("^[\\w.\\- ]+\\s*[=:]"));
        const QString text = QString::fromUtf8(line.sliced(start, end - start).toByteArray());
        if (section.match(text).hasMatch())
            return 70;
        return keyValue.match(text).hasMatch() ? 40 : 0;
    }
    return 0;
}

SyntaxHighlighter *IniFormat::createHighlighter() const
{
    return new IniHighlighter;
}

StructureTree IniFormat::analyze(QByteArrayView text, const std::atomic_bool &cancelled) const
{
    StructureTree tree;
    int section = -1;
    QSet<QByteArray> keys; // of the current section
    QSet<QByteArray> sections;
    const bool duplicates = g_reportDuplicates;
    const auto error = [&](qint64 offset, qint64 length, const QString &message) {
        if (tree.errors.size() < kMaxErrors)
            tree.errors.push_back({offset, length, message});
    };
    for (qsizetype lineStart = 0; lineStart < text.size() && !cancelled;) {
        qsizetype lineEnd = text.indexOf('\n', lineStart);
        if (lineEnd < 0)
            lineEnd = text.size();
        const QByteArrayView line = text.sliced(lineStart, lineEnd - lineStart);
        const qsizetype start = skipBlanks(line, 0);
        const qsizetype end = trimEnd(line, line.size());
        const qint64 base = lineStart;
        lineStart = lineEnd + 1;
        if (start >= end || isComment(line[start]))
            continue;

        if (line[start] == '[') {
            const qsizetype close = line.indexOf(']', start);
            if (close < 0)
                error(base + end, 0, message(QT_TRANSLATE_NOOP("wplus::IniFormat", "Missing ]")));
            const qsizetype nameStart = skipBlanks(line, start + 1);
            const qsizetype nameEnd = trimEnd(line, close < 0 ? end : close);
            if (nameEnd <= nameStart)
                error(base + start, end - start, message(QT_TRANSLATE_NOOP("wplus::IniFormat", "The section has no name")));
            StructureNode node;
            node.kind = StructureNode::Kind::Section;
            node.start = base + start;
            node.end = base + end;
            node.closed = close >= 0;
            node.index = int(std::count_if(tree.nodes.begin(), tree.nodes.end(), [](const StructureNode &n) {
                return n.kind == StructureNode::Kind::Section;
            }));
            node.nameStart = base + nameStart;
            node.nameLength = int(std::max<qsizetype>(0, nameEnd - nameStart));
            const QByteArray sectionName = line.sliced(nameStart, std::max<qsizetype>(0, nameEnd - nameStart)).toByteArray();
            if (duplicates && !sectionName.isEmpty() && sections.contains(sectionName) && tree.errors.size() < kMaxErrors)
                tree.errors.push_back({node.nameStart, node.nameLength,
                                       message(QT_TRANSLATE_NOOP("wplus::IniFormat", "The section [%1] appears twice"))
                                           .arg(QString::fromUtf8(sectionName)),
                                       SyntaxError::Severity::Warning});
            sections.insert(sectionName);
            tree.nodes.push_back(node);
            section = int(tree.nodes.size()) - 1;
            keys.clear();
            continue;
        }

        const qsizetype separator = separatorIn(line, start);
        if (separator < 0) {
            error(base + start, end - start, message(QT_TRANSLATE_NOOP("wplus::IniFormat", "Expected key = value")));
            continue;
        }
        const qsizetype keyEnd = trimEnd(line, separator);
        if (keyEnd <= start) {
            error(base + separator, 0, message(QT_TRANSLATE_NOOP("wplus::IniFormat", "The key is missing")));
            continue;
        }
        const QByteArray key = line.sliced(start, keyEnd - start).toByteArray();
        if (duplicates && keys.contains(key))
            error(base + start, keyEnd - start, message(QT_TRANSLATE_NOOP("wplus::IniFormat", "Duplicate key \"%1\" in this section")).arg(QString::fromUtf8(key)));
        keys.insert(key);
        StructureNode node;
        node.kind = StructureNode::Kind::Scalar;
        node.start = base + std::min(skipBlanks(line, separator + 1), end);
        node.end = base + end;
        node.parent = section;
        node.depth = section >= 0 ? 1 : 0;
        node.nameStart = base + start;
        node.nameLength = int(keyEnd - start);
        if (section >= 0) {
            StructureNode &parent = tree.nodes[size_t(section)];
            node.index = parent.childCount++;
            parent.end = base + end; // a section reaches to its last key
        }
        tree.nodes.push_back(node);
    }
    return tree;
}

std::optional<TypingAction> IniFormat::typed(char32_t character, const TypingContext &context) const
{
    const QByteArrayView before = context.before;
    const QByteArrayView after = context.after;
    const char next = after.isEmpty() ? 0 : after.front();
    const bool lineStart = skipBlanks(before, 0) == before.size();
    if (character == U'[' && lineStart && (next == 0 || next == '\n' || next == '\r'))
        return TypingAction{"[]", 1, 0, 0};
    if (character == U']' && next == ']')
        return TypingAction{"]", -1, 1, 0};
    if (character == U'=') {
        const qsizetype start = skipBlanks(before, 0);
        if (start < before.size() && before[start] != '[' && !isComment(before[start]) && before.indexOf('=') < 0
            && before.indexOf(':') < 0)
            return TypingAction{before.endsWith(' ') ? "= " : " = ", -1, 0, 0};
    }
    return std::nullopt;
}

std::optional<TypingAction> IniFormat::backspace(const TypingContext &context) const
{
    if (context.before.endsWith('[') && context.after.startsWith(']'))
        return TypingAction{QByteArray(), -1, 1, 1};
    return std::nullopt;
}

CompletionResult IniFormat::complete(const CompletionRequest &request) const
{
    CompletionResult result;
    if (!request.tree)
        return result;
    const QByteArrayView before = request.before;
    const qsizetype start = skipBlanks(before, 0);
    if (start < before.size() && (before[start] == '[' || isComment(before[start])))
        return result;
    if (separatorIn(before, start) >= 0)
        return result; // a value, not a key
    const QByteArray prefix = before.sliced(start).toByteArray();
    if (request.typed != 0 && prefix.isEmpty())
        return result;

    const auto &nodes = request.tree->nodes;
    const int section = request.container >= 0 && nodes[size_t(request.container)].kind == StructureNode::Kind::Section
                            ? request.container
                            : -1;
    const auto name = [&](const StructureNode &node) { return request.read(node.nameStart, node.nameLength); };
    QSet<QByteArray> present;
    std::map<QByteArray, int> sections; // key -> number of other sections that have it
    std::map<QByteArray, int> order;
    QSet<QPair<int, QByteArray>> counted;
    for (const StructureNode &node : nodes) {
        if (node.kind != StructureNode::Kind::Scalar)
            continue;
        const QByteArray key = name(node);
        if (node.parent == section) {
            if (!(node.nameStart <= request.offset && request.offset <= node.nameStart + node.nameLength))
                present.insert(key);
            continue;
        }
        if (!counted.contains({node.parent, key})) {
            counted.insert({node.parent, key});
            ++sections[key];
            order.try_emplace(key, int(order.size()));
        }
    }
    std::vector<std::pair<QByteArray, int>> candidates;
    const QByteArray lowered = prefix.toLower();
    for (const auto &[key, count] : sections) {
        if (present.contains(key) || key == prefix || (!lowered.isEmpty() && !key.toLower().contains(lowered)))
            continue;
        candidates.emplace_back(key, count);
    }
    std::sort(candidates.begin(), candidates.end(), [&](const auto &a, const auto &b) {
        const bool aStarts = a.first.toLower().startsWith(lowered);
        const bool bStarts = b.first.toLower().startsWith(lowered);
        if (aStarts != bStarts)
            return aStarts;
        if (a.second != b.second)
            return a.second > b.second;
        return order[a.first] < order[b.first];
    });
    result.replaceBefore = before.size() - start;
    for (const auto &[key, count] : candidates) {
        CompletionItem item;
        item.label = QString::fromUtf8(key);
        item.detail = QCoreApplication::translate("wplus::IniFormat", "in %n section(s)", nullptr, count);
        item.text = key + " = ";
        result.items.push_back(item);
        if (result.items.size() >= 50)
            break;
    }
    return result;
}

std::optional<InlineSuggestion> IniFormat::suggestInline(const CompletionRequest &request) const
{
    if (!request.tree)
        return std::nullopt;
    const QByteArrayView before = request.before;
    const qsizetype start = skipBlanks(before, 0);
    const qsizetype separator = separatorIn(before, start);
    if (separator < 0 || start >= before.size() || before[start] == '[' || isComment(before[start]))
        return std::nullopt;
    const QByteArray key = before.sliced(start, trimEnd(before, separator) - start).toByteArray();
    const QByteArrayView typed = before.sliced(skipBlanks(before, separator + 1));
    // The values of this key in the sections before, as JSON-like values for the prediction.
    QList<QByteArray> values;
    for (const StructureNode &node : request.tree->nodes) {
        if (node.kind != StructureNode::Kind::Scalar || node.parent < 0 || node.start >= request.offset - typed.size()
            || request.read(node.nameStart, node.nameLength) != key)
            continue;
        const QByteArray value = request.read(node.start, node.end - node.start);
        values << (valueKind(value) == TokenKind::Number ? value : '"' + value + '"');
    }
    QByteArray next = JsonFormat::predictNext(values.mid(std::max<qsizetype>(0, values.size() - 50)));
    if (next.startsWith('"'))
        next = next.mid(1, next.size() - 2);
    if (next.isEmpty() || !next.startsWith(typed) || next.size() == typed.size())
        return std::nullopt;
    return InlineSuggestion{next.mid(typed.size()), 0};
}

QString IniFormat::path(const StructureTree &tree, int node, const std::function<QByteArray(qint64, qint64)> &read) const
{
    const StructureNode &current = tree.nodes[size_t(node)];
    const auto name = [&](const StructureNode &n) { return QString::fromUtf8(read(n.nameStart, n.nameLength)); };
    if (current.kind == StructureNode::Kind::Section)
        return QLatin1Char('[') + name(current) + QLatin1Char(']');
    if (current.parent < 0)
        return name(current);
    return QLatin1Char('[') + name(tree.nodes[size_t(current.parent)]) + QStringLiteral("] › ") + name(current);
}

QString IniPlugin::name() const
{
    return tr("INI");
}

QString IniPlugin::description() const
{
    return tr("Highlighting, sections, folding and suggestions for INI files.");
}

IniFormat::Options IniFormat::options() const
{
    return {Comments(g_comments.load()), g_reportDuplicates.load()};
}

void IniFormat::setOptions(const Options &options)
{
    g_comments = int(options.comments);
    g_reportDuplicates = options.reportDuplicates;
    m_commentSyntax.line = options.comments == Comments::Hash ? QStringLiteral("#") : QStringLiteral(";"); // Edit > Comment
}

void IniPlugin::initialize(PluginHost &host)
{
    m_host = &host;
    IniFormat::Options options;
    options.comments = IniFormat::Comments(std::clamp(host.value(QStringLiteral("comments"), 0).toInt(), 0, 2));
    options.reportDuplicates = host.value(QStringLiteral("reportDuplicates"), options.reportDuplicates).toBool();
    m_format.setOptions(options);
    host.addFormat(&m_format);
}

void IniPlugin::setOptions(const IniFormat::Options &options)
{
    if (options == m_format.options())
        return;
    m_format.setOptions(options);
    if (!m_host)
        return;
    m_host->setValue(QStringLiteral("comments"), int(options.comments));
    m_host->setValue(QStringLiteral("reportDuplicates"), options.reportDuplicates);
    m_host->removeFormat(&m_format); // open documents are highlighted and analyzed again
    m_host->addFormat(&m_format);
}

// Preferences > Plugins > INI.
PluginSettingsPage *IniPlugin::createSettingsPage(QWidget *parent)
{
    auto *page = new SimpleSettingsPage(parent);
    const IniFormat::Options options = m_format.options();
    auto *comments = new QComboBox(page);
    comments->setObjectName(QStringLiteral("iniComments"));
    comments->addItem(tr("; and #"), int(IniFormat::Comments::Both));
    comments->addItem(tr("Only ; (# belongs to the value)"), int(IniFormat::Comments::Semicolon));
    comments->addItem(tr("Only # (; belongs to the value)"), int(IniFormat::Comments::Hash));
    comments->setCurrentIndex(comments->findData(int(options.comments)));
    auto *duplicates = new QCheckBox(tr("Report a key used twice in one section and a section that appears twice"), page);
    duplicates->setObjectName(QStringLiteral("iniReportDuplicates"));
    duplicates->setChecked(options.reportDuplicates);
    auto *form = new QFormLayout;
    form->addRow(tr("Comments start with:"), comments);
    auto *layout = new QVBoxLayout(page);
    layout->addLayout(form);
    layout->addWidget(duplicates);
    layout->addStretch();
    page->onApply([this, comments, duplicates] {
        setOptions({IniFormat::Comments(comments->currentData().toInt()), duplicates->isChecked()});
    });
    return page;
}

void IniPlugin::shutdown()
{
    if (m_host)
        m_host->removeFormat(&m_format);
}

} // namespace wplus
