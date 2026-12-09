#include "IniData.h"

#include <QCoreApplication>

namespace wplus {

namespace {

class Text
{
    Q_DECLARE_TR_FUNCTIONS(wplus::IniFormat)
};

void setMember(DataValue &object, const QString &key, DataValue value)
{
    for (auto &[name, existing] : object.members) {
        if (name == key) {
            existing = std::move(value);
            return;
        }
    }
    object.members.emplace_back(key, std::move(value));
}

QByteArray scalarText(const DataValue &value, bool &changed)
{
    if (value.kind == DataValue::Kind::Null)
        return {};
    QString text = value.text;
    if (value.kind != DataValue::Kind::String)
        return text.toUtf8();
    if (text.contains(QLatin1Char('\n')) || text.contains(QLatin1Char('\r'))) {
        changed = true;
        text.replace(QLatin1String("\r\n"), QLatin1String("\\n")).replace(QLatin1Char('\n'), QLatin1String("\\n")).replace(QLatin1Char('\r'), QLatin1String("\\n"));
    }
    // Quotes keep spaces at the ends and texts that would read back as numbers or true/false.
    const bool quote = text.isEmpty() || text.front().isSpace() || text.back().isSpace() || text.startsWith(QLatin1Char(';'))
                       || text.startsWith(QLatin1Char('#')) || text.startsWith(QLatin1Char('"'))
                       || plainDataValue(text).kind != DataValue::Kind::String;
    return quote ? '"' + text.toUtf8() + '"' : text.toUtf8();
}

class Writer
{
public:
    explicit Writer(const DataWriteOptions &options)
        : m_options(options)
    {
    }

    // The keys of `value` (an object) as lines; its objects and lists of objects as sections
    // (collected in `sections`, written after the keys).
    void keys(const DataValue &value, const QString &path, QByteArray &out, std::vector<std::pair<QString, const DataValue *>> &sections)
    {
        for (const auto &[key, member] : value.members)
            entry(key, member, path, out, sections);
    }

    void section(const QString &name, const DataValue &value, QByteArray &out)
    {
        if (!out.isEmpty())
            out += m_options.newline;
        out += '[' + name.toUtf8() + ']' + m_options.newline;
        std::vector<std::pair<QString, const DataValue *>> sections;
        keys(value, name, out, sections);
        for (const auto &[child, data] : sections)
            section(child, *data, out);
    }

    bool deep = false;
    bool newlines = false;

private:
    void entry(const QString &key, const DataValue &member, const QString &path, QByteArray &out,
               std::vector<std::pair<QString, const DataValue *>> &sections)
    {
        const QString full = path.isEmpty() ? key : path + QLatin1Char('.') + key;
        if (member.kind == DataValue::Kind::Object && !member.members.empty()) {
            if (!path.isEmpty())
                deep = true;
            sections.emplace_back(full, &member);
        } else if (member.kind == DataValue::Kind::Array && !member.items.empty()) {
            deep = true;
            for (size_t i = 0; i < member.items.size(); ++i) {
                const QString indexed = QStringLiteral("%1[%2]").arg(key).arg(i);
                const DataValue &item = member.items[i];
                if (item.kind == DataValue::Kind::Object && !item.members.empty())
                    sections.emplace_back(path.isEmpty() ? indexed : path + QLatin1Char('.') + indexed, &item);
                else if (item.kind == DataValue::Kind::Array && !item.items.empty())
                    entry(indexed, item, path, out, sections);
                else
                    out += indexed.toUtf8() + '=' + scalarText(item, newlines) + m_options.newline;
            }
        } else {
            out += key.toUtf8() + '=' + (member.isScalar() ? scalarText(member, newlines) : QByteArray()) + m_options.newline;
        }
    }

    const DataWriteOptions &m_options;
};

} // namespace

bool IniDataConverter::read(QByteArrayView text, DataValue &value, QStringList &notes, QString &) const
{
    value = DataValue::object();
    DataValue *section = &value;
    bool comments = false;
    QString content = QString::fromUtf8(text);
    if (content.startsWith(QChar(0xFEFF)))
        content.remove(0, 1);
    for (const QString &raw : content.split(QLatin1Char('\n'))) {
        const QString line = raw.trimmed();
        if (line.isEmpty())
            continue;
        if (line.startsWith(QLatin1Char(';')) || line.startsWith(QLatin1Char('#'))) {
            comments = true;
            continue;
        }
        if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']'))) {
            const QString name = line.mid(1, line.size() - 2).trimmed();
            DataValue *existing = nullptr;
            for (auto &[key, member] : value.members) {
                if (key == name && member.kind == DataValue::Kind::Object)
                    existing = &member;
            }
            if (!existing) {
                value.members.emplace_back(name, DataValue::object());
                existing = &value.members.back().second;
            }
            section = existing;
            continue;
        }
        qsizetype separator = line.indexOf(QLatin1Char('='));
        if (separator < 0)
            separator = line.indexOf(QLatin1Char(':'));
        const QString key = (separator < 0 ? line : line.left(separator)).trimmed();
        QString data = separator < 0 ? QString() : line.mid(separator + 1).trimmed();
        DataValue item;
        if (data.size() >= 2 && (data.front() == QLatin1Char('"') || data.front() == QLatin1Char('\'')) && data.back() == data.front())
            item = DataValue::string(data.mid(1, data.size() - 2));
        else if (separator < 0 || data.isEmpty())
            item = separator < 0 ? DataValue::null() : DataValue::string(QString());
        else
            item = plainDataValue(data);
        setMember(*section, key, std::move(item));
    }
    if (comments)
        notes << Text::tr("Comments were left out.");
    return true;
}

bool IniDataConverter::write(const DataValue &value, const DataWriteOptions &options, QByteArray &text, QStringList &notes,
                             QString &error) const
{
    text.clear();
    if (value.kind != DataValue::Kind::Object) {
        error = Text::tr("INI files need keys at the top level, not a list or a single value.");
        return false;
    }
    Writer writer(options);
    std::vector<std::pair<QString, const DataValue *>> sections;
    writer.keys(value, QString(), text, sections);
    for (const auto &[name, data] : sections)
        writer.section(name, *data, text);
    if (writer.deep)
        notes << Text::tr("Nested values became sections with dotted names ([a.b]) and lists keys like key[0].");
    if (writer.newlines)
        notes << Text::tr("Line breaks in values were written as \\n.");
    return true;
}

} // namespace wplus
