#include "TomlPlugin.h"
#include "TomlParse.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QSet>

#include <algorithm>
#include <map>

namespace wplus {

namespace {

QString message(const char *text)
{
    return QCoreApplication::translate("wplus::TomlFormat", text);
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

class TomlHighlighter : public SyntaxHighlighter
{
public:
    void highlightLine(QByteArrayView line, std::vector<Token> &tokens) const override { toml::highlightLine(line, tokens); }
};

// ---- writing

QByteArray quoted(const QString &text)
{
    QByteArray out = "\"";
    for (const QChar c : text) {
        switch (c.unicode()) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        default:
            if (c.unicode() < 0x20 || c.unicode() == 0x7F)
                out += QStringLiteral("\\u%1").arg(uint(c.unicode()), 4, 16, QLatin1Char('0')).toLatin1();
            else
                out += QString(c).toUtf8();
        }
    }
    return out + '"';
}

QByteArray keyText(const QString &key)
{
    return toml::isBareKey(key) ? key.toUtf8() : quoted(key);
}

bool isTable(const DataValue &value)
{
    return value.kind == DataValue::Kind::Object;
}

bool isArrayOfTables(const DataValue &value)
{
    return value.kind == DataValue::Kind::Array && !value.items.empty()
           && std::all_of(value.items.begin(), value.items.end(), [](const DataValue &item) { return isTable(item); });
}

class Writer
{
public:
    Writer(const DataWriteOptions &options, QStringList &notes) : m_options(options), m_notes(notes) {}

    QByteArray out;

    // Values of a table, then its tables and arrays of tables.
    void table(const DataValue &object, const QByteArray &path)
    {
        for (const auto &[key, value] : object.members) {
            if (isTable(value) || isArrayOfTables(value))
                continue;
            if (value.kind == DataValue::Kind::Null) {
                nullLeftOut();
                continue;
            }
            out += keyText(key) + " = " + inlineValue(value) + m_options.newline;
        }
        for (const auto &[key, value] : object.members) {
            const QByteArray name = path.isEmpty() ? keyText(key) : path + '.' + keyText(key);
            if (isTable(value)) {
                // A table with only tables in it needs no header of its own.
                const bool header = value.members.empty()
                                    || std::any_of(value.members.begin(), value.members.end(), [](const auto &m) {
                                           return !isTable(m.second) && !isArrayOfTables(m.second);
                                       });
                if (header)
                    out += separator() + '[' + name + ']' + m_options.newline;
                table(value, name);
            } else if (isArrayOfTables(value)) {
                for (const DataValue &item : value.items) {
                    out += separator() + "[[" + name + "]]" + m_options.newline;
                    table(item, name);
                }
            }
        }
    }

private:
    const DataWriteOptions &m_options;
    QStringList &m_notes;

    QByteArray separator() const { return out.isEmpty() ? QByteArray() : m_options.newline; }

    void nullLeftOut()
    {
        const QString text = message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "Null values were left out (TOML has no null)."));
        if (!m_notes.contains(text))
            m_notes << text;
    }

    QByteArray inlineValue(const DataValue &value)
    {
        switch (value.kind) {
        case DataValue::Kind::Null: nullLeftOut(); return "\"\"";
        case DataValue::Kind::Bool:
        case DataValue::Kind::Number: return value.text.toUtf8();
        case DataValue::Kind::String: return quoted(value.text);
        case DataValue::Kind::Array: {
            QByteArray text = "[";
            bool first = true;
            for (const DataValue &item : value.items) {
                if (item.kind == DataValue::Kind::Null) {
                    nullLeftOut();
                    continue;
                }
                text += (first ? "" : ", ") + inlineValue(item);
                first = false;
            }
            return text + ']';
        }
        case DataValue::Kind::Object: {
            if (value.members.empty())
                return "{}";
            QByteArray text = "{ ";
            bool first = true;
            for (const auto &[key, item] : value.members) {
                if (item.kind == DataValue::Kind::Null) {
                    nullLeftOut();
                    continue;
                }
                text += (first ? "" : ", ") + keyText(key) + " = " + inlineValue(item);
                first = false;
            }
            return text + " }";
        }
        }
        return {};
    }
};

} // namespace

bool TomlDataConverter::read(QByteArrayView text, DataValue &value, QStringList &notes, QString &error) const
{
    if (text.startsWith("\xEF\xBB\xBF"))
        text = text.sliced(3);
    return toml::parse(text, nullptr, nullptr, &value, &notes, &error);
}

bool TomlDataConverter::write(const DataValue &value, const DataWriteOptions &options, QByteArray &text, QStringList &notes,
                              QString &error) const
{
    if (value.kind != DataValue::Kind::Object) {
        error = message(QT_TRANSLATE_NOOP("wplus::TomlFormat", "TOML needs an object at the top."));
        return false;
    }
    Writer writer(options, notes);
    writer.table(value, {});
    text = writer.out;
    return true;
}

int TomlFormat::detect(const QString &fileName, QByteArrayView head) const
{
    Q_UNUSED(head);
    const QFileInfo info(fileName);
    if (info.suffix().compare(QLatin1String("toml"), Qt::CaseInsensitive) == 0)
        return 100;
    static const QStringList names{QStringLiteral("pipfile"), QStringLiteral("cargo.lock"), QStringLiteral("poetry.lock"),
                                   QStringLiteral("uv.lock"), QStringLiteral("pdm.lock")};
    return names.contains(info.fileName().toLower()) ? 100 : 0;
}

SyntaxHighlighter *TomlFormat::createHighlighter() const
{
    return new TomlHighlighter;
}

StructureTree TomlFormat::analyze(QByteArrayView text, const std::atomic_bool &cancelled) const
{
    StructureTree tree;
    toml::parse(text, &cancelled, &tree, nullptr, nullptr, nullptr);
    return tree;
}

std::optional<TypingAction> TomlFormat::typed(char32_t character, const TypingContext &context) const
{
    const QByteArrayView before = context.before;
    const QByteArrayView after = context.after;
    const char next = after.isEmpty() ? 0 : after.front();
    const bool lineStart = skipBlanks(before, 0) == before.size();
    if (character == U'[' && (next == 0 || next == '\n' || next == '\r'))
        return TypingAction{"[]", 1, 0, 0};
    if (character == U']' && next == ']')
        return TypingAction{"]", -1, 1, 0};
    if (character == U'{' && !lineStart && (next == 0 || next == '\n' || next == '\r'))
        return TypingAction{"{}", 1, 0, 0};
    if (character == U'}' && next == '}')
        return TypingAction{"}", -1, 1, 0};
    if (character == U'=') {
        const qsizetype start = skipBlanks(before, 0);
        if (start < before.size() && before[start] != '[' && before[start] != '#' && !before.contains('=') && !before.contains('"')
            && !before.contains('\''))
            return TypingAction{before.endsWith(' ') ? "= " : " = ", -1, 0, 0};
    }
    return std::nullopt;
}

std::optional<TypingAction> TomlFormat::backspace(const TypingContext &context) const
{
    if ((context.before.endsWith('[') && context.after.startsWith(']')) || (context.before.endsWith('{') && context.after.startsWith('}')))
        return TypingAction{QByteArray(), -1, 1, 1};
    return std::nullopt;
}

CompletionResult TomlFormat::complete(const CompletionRequest &request) const
{
    CompletionResult result;
    if (!request.tree)
        return result;
    const QByteArrayView before = request.before;
    const qsizetype start = skipBlanks(before, 0);
    if (start < before.size() && (before[start] == '[' || before[start] == '#'))
        return result;
    if (before.indexOf('=', start) >= 0)
        return result; // a value, not a key
    const QByteArray prefix = before.sliced(start).toByteArray();
    if (request.typed != 0 && prefix.isEmpty())
        return result;
    const auto &nodes = request.tree->nodes;
    // The table around the caret: the last section starting before it.
    int section = -1;
    for (int i = 0; i < int(nodes.size()); ++i)
        if (nodes[size_t(i)].kind == StructureNode::Kind::Section && nodes[size_t(i)].start <= request.offset)
            section = i;
    if (request.container >= 0 && nodes[size_t(request.container)].kind != StructureNode::Kind::Section)
        return result; // inside an array or inline table
    const auto name = [&](const StructureNode &node) { return request.read(node.nameStart, node.nameLength); };
    const QByteArray sectionName = section >= 0 ? name(nodes[size_t(section)]) : QByteArray();
    QSet<QByteArray> present;
    std::map<QByteArray, std::pair<int, int>> counts; // key -> {sections with the same name, other sections}
    QSet<QPair<int, QByteArray>> counted;
    for (const StructureNode &node : nodes) {
        if (node.nameStart < 0 || node.kind == StructureNode::Kind::Section)
            continue;
        if (node.parent >= 0 && nodes[size_t(node.parent)].kind != StructureNode::Kind::Section)
            continue; // keys of inline tables
        const QByteArray key = name(node);
        if (node.parent == section) {
            if (!(node.nameStart <= request.offset && request.offset <= node.nameStart + node.nameLength))
                present.insert(key);
            continue;
        }
        if (counted.contains({node.parent, key}))
            continue;
        counted.insert({node.parent, key});
        const bool same = node.parent >= 0 && section >= 0 && name(nodes[size_t(node.parent)]) == sectionName;
        auto &count = counts[key];
        (same ? count.first : count.second) += 1;
    }
    std::vector<std::pair<QByteArray, std::pair<int, int>>> candidates;
    const QByteArray lowered = prefix.toLower();
    for (const auto &[key, count] : counts) {
        if (present.contains(key) || key == prefix || (!lowered.isEmpty() && !key.toLower().contains(lowered)))
            continue;
        candidates.emplace_back(key, count);
    }
    std::stable_sort(candidates.begin(), candidates.end(), [&](const auto &a, const auto &b) {
        const bool aStarts = a.first.toLower().startsWith(lowered);
        const bool bStarts = b.first.toLower().startsWith(lowered);
        if (aStarts != bStarts)
            return aStarts;
        if (a.second.first != b.second.first)
            return a.second.first > b.second.first;
        return a.second.second > b.second.second;
    });
    result.replaceBefore = before.size() - start;
    for (const auto &[key, count] : candidates) {
        CompletionItem item;
        item.label = QString::fromUtf8(key);
        item.detail = count.first > 0
                          ? QCoreApplication::translate("wplus::TomlFormat", "in %n table(s) of this name", nullptr, count.first)
                          : QCoreApplication::translate("wplus::TomlFormat", "in %n other table(s)", nullptr, count.second);
        item.text = key + " = ";
        result.items.push_back(item);
        if (result.items.size() >= 50)
            break;
    }
    return result;
}

QString TomlFormat::path(const StructureTree &tree, int node, const std::function<QByteArray(qint64, qint64)> &read) const
{
    QStringList parts;
    for (int i = node; i >= 0; i = tree.nodes[size_t(i)].parent) {
        const StructureNode &n = tree.nodes[size_t(i)];
        if (n.kind == StructureNode::Kind::Section) {
            QString name = QString::fromUtf8(read(n.nameStart, n.nameLength)).remove(QLatin1Char(' ')).remove(QLatin1Char('\t'));
            if (read(n.start, 2) == "[[") {
                // The element of the array of tables: count the ones before with this name.
                int index = 0;
                for (int j = 0; j < i; ++j) {
                    const StructureNode &other = tree.nodes[size_t(j)];
                    if (other.kind == StructureNode::Kind::Section && read(other.start, 2) == "[["
                        && QString::fromUtf8(read(other.nameStart, other.nameLength)).remove(QLatin1Char(' ')).remove(QLatin1Char('\t')) == name)
                        ++index;
                }
                name += QStringLiteral("[%1]").arg(index);
            }
            parts.prepend(name);
        } else if (n.nameStart >= 0) {
            parts.prepend(QLatin1Char('.') + QString::fromUtf8(read(n.nameStart, n.nameLength)));
        } else {
            parts.prepend(QStringLiteral("[%1]").arg(n.index));
        }
    }
    QString path = parts.join(QString());
    if (path.startsWith(QLatin1Char('.')))
        path.remove(0, 1);
    return path;
}

QString TomlPlugin::name() const
{
    return tr("TOML");
}

QString TomlPlugin::description() const
{
    return tr("Highlighting, tables, folding, checks and conversion for TOML files.");
}

void TomlPlugin::initialize(PluginHost &host)
{
    m_host = &host;
    host.addFormat(&m_format);
}

void TomlPlugin::shutdown()
{
    if (m_host)
        m_host->removeFormat(&m_format);
}

} // namespace wplus
