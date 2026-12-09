#include "XmlData.h"

#include <QCoreApplication>
#include <QSet>
#include <QXmlStreamReader>

namespace wplus {

namespace {

class Text
{
    Q_DECLARE_TR_FUNCTIONS(wplus::XmlFormat)
};

constexpr int kMaxDepth = 1000;

struct Frame
{
    QString name;
    DataValue object = DataValue::object();
    QString text;
    QSet<QString> repeated; // member names that became lists by repetition
};

void addMember(Frame &frame, const QString &name, DataValue value)
{
    for (auto &[key, existing] : frame.object.members) {
        if (key != name)
            continue;
        if (!frame.repeated.contains(name)) { // the second one: a list of both
            DataValue list = DataValue::array();
            list.items.push_back(std::move(existing));
            existing = std::move(list);
            frame.repeated.insert(name);
        }
        existing.items.push_back(std::move(value));
        return;
    }
    frame.object.members.emplace_back(name, std::move(value));
}

DataValue finish(Frame &frame)
{
    const QString trimmed = frame.text.trimmed();
    if (frame.object.members.empty())
        return trimmed.isEmpty() ? DataValue::null() : plainDataValue(trimmed);
    if (!trimmed.isEmpty()) {
        const bool taken = frame.object.member(QStringLiteral("value")) != nullptr;
        frame.object.members.emplace_back(taken ? QStringLiteral("#text") : QStringLiteral("value"), plainDataValue(trimmed));
    }
    return std::move(frame.object);
}

QByteArray escaped(const QString &text)
{
    QByteArray out;
    for (const char c : text.toUtf8()) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        default: out += c;
        }
    }
    return out;
}

class Writer
{
public:
    Writer(const DataWriteOptions &options, QStringList &notes)
        : m_options(options)
        , m_notes(notes)
    {
    }

    void element(const QString &key, const DataValue &value, const QByteArray &prefix, QByteArray &out, int depth)
    {
        const QString name = XmlDataConverter::elementName(key);
        if (name != key && !m_renamed) {
            m_renamed = true;
            m_notes << Text::tr("Keys that are no valid XML names were changed (e.g. spaces became _).");
        }
        const QByteArray tag = name.toUtf8();
        if (value.kind == DataValue::Kind::Null || (value.kind == DataValue::Kind::Object && value.members.empty())
            || (value.kind == DataValue::Kind::Array && value.items.empty())) {
            out += prefix + '<' + tag + "/>" + m_options.newline;
            return;
        }
        if (value.isScalar()) {
            out += prefix + '<' + tag + '>' + escaped(value.text) + "</" + tag + '>' + m_options.newline;
            return;
        }
        out += prefix + '<' + tag + '>' + m_options.newline;
        children(value, prefix + m_options.indent, out, depth + 1);
        out += prefix + "</" + tag + '>' + m_options.newline;
    }

    // The members of an object (a list repeats its element), or the items of a list as <item>.
    void children(const DataValue &value, const QByteArray &prefix, QByteArray &out, int depth)
    {
        if (depth > kMaxDepth)
            return;
        if (value.kind == DataValue::Kind::Object) {
            for (const auto &[key, member] : value.members) {
                if (member.kind == DataValue::Kind::Array && !member.items.empty()) {
                    for (const DataValue &item : member.items)
                        element(key, item, prefix, out, depth);
                } else {
                    element(key, member, prefix, out, depth);
                }
            }
        } else if (value.kind == DataValue::Kind::Array) {
            for (const DataValue &item : value.items)
                element(QStringLiteral("item"), item, prefix, out, depth);
        }
    }

private:
    const DataWriteOptions &m_options;
    QStringList &m_notes;
    bool m_renamed = false;
};

} // namespace

QString XmlDataConverter::elementName(const QString &key)
{
    QString name;
    for (const QChar c : key)
        name += c.isLetterOrNumber() || c == QLatin1Char('_') || c == QLatin1Char('-') || c == QLatin1Char('.') || c == QLatin1Char(':')
                    ? c
                    : QLatin1Char('_');
    if (name.isEmpty() || !(name.front().isLetter() || name.front() == QLatin1Char('_')))
        name.prepend(QLatin1Char('_'));
    return name;
}

bool XmlDataConverter::read(QByteArrayView text, DataValue &value, QStringList &notes, QString &error) const
{
    QXmlStreamReader reader(text.toByteArray());
    reader.setNamespaceProcessing(false); // names with their prefix ("s:Envelope")
    std::vector<Frame> stack;
    stack.push_back({QString(), DataValue::object(), {}, {}}); // above the root element
    bool comments = false;
    bool attributes = false;
    while (!reader.atEnd()) {
        reader.readNext();
        if (reader.isStartElement()) {
            if (stack.size() > size_t(kMaxDepth)) {
                error = Text::tr("The data is nested too deeply.");
                return false;
            }
            Frame frame;
            frame.name = reader.qualifiedName().toString();
            for (const QXmlStreamAttribute &attribute : reader.attributes()) {
                attributes = true;
                addMember(frame, attribute.qualifiedName().toString(), plainDataValue(attribute.value().toString()));
            }
            stack.push_back(std::move(frame));
        } else if (reader.isEndElement()) {
            Frame frame = std::move(stack.back());
            stack.pop_back();
            addMember(stack.back(), frame.name, finish(frame));
        } else if (reader.isCharacters() && stack.size() > 1) {
            stack.back().text += reader.text();
        } else if (reader.isComment()) {
            comments = true;
        }
    }
    if (reader.hasError()) {
        error = Text::tr("XML line %1: %2").arg(reader.lineNumber()).arg(reader.errorString());
        return false;
    }
    value = std::move(stack.front().object);
    if (attributes)
        notes << Text::tr("Attributes became normal keys; converted back to XML they become elements.");
    if (comments)
        notes << Text::tr("Comments were left out.");
    return true;
}

bool XmlDataConverter::write(const DataValue &value, const DataWriteOptions &options, QByteArray &text, QStringList &notes,
                             QString &) const
{
    text = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>" + options.newline;
    Writer writer(options, notes);
    // One key with an object or a value: that is the root element; else everything in <root>.
    if (value.kind == DataValue::Kind::Object && value.members.size() == 1 && value.members.front().second.kind != DataValue::Kind::Array) {
        writer.element(value.members.front().first, value.members.front().second, QByteArray(), text, 0);
    } else {
        writer.element(QStringLiteral("root"), value, QByteArray(), text, 0);
        notes << Text::tr("The data has no single top-level key: it was put into <root>.");
    }
    return true;
}

} // namespace wplus
