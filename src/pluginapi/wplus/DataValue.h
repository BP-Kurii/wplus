#pragma once

// Converting between data formats (plugin API 1.28). Part of the plugin API
// (PluginApi.h includes it); only QtCore, so w+'s core can use the readers too.

#include <QByteArray>
#include <QByteArrayView>
#include <QString>
#include <QStringList>

#include <utility>
#include <vector>

namespace wplus {

// A value of JSON, YAML, XML, INI ...: objects keep the order of their keys (keys may repeat),
// numbers keep the way they were written.
struct DataValue
{
    enum class Kind : quint8 { Null, Bool, Number, String, Object, Array };
    Kind kind = Kind::Null;
    QString text;                                       // String: the text; Number: a JSON number ("1.50"); Bool: "true"/"false"
    std::vector<std::pair<QString, DataValue>> members; // Object, in order
    std::vector<DataValue> items;                       // Array

    // Defined below the struct: clang with libstdc++ cannot build the implicit one here (it
    // needs std::pair<QString, DataValue> complete while DataValue is not); the arguments keep
    // {kind, text, members, items} working as before.
    DataValue(Kind kind = Kind::Null, QString text = {}, std::vector<std::pair<QString, DataValue>> members = {},
              std::vector<DataValue> items = {});

    static DataValue null() { return {}; }
    static DataValue boolean(bool value) { return {Kind::Bool, value ? QStringLiteral("true") : QStringLiteral("false"), {}, {}}; }
    static DataValue number(const QString &text) { return {Kind::Number, text, {}, {}}; }
    static DataValue string(const QString &text) { return {Kind::String, text, {}, {}}; }
    static DataValue object() { return {Kind::Object, {}, {}, {}}; }
    static DataValue array() { return {Kind::Array, {}, {}, {}}; }

    bool isScalar() const { return kind != Kind::Object && kind != Kind::Array; }
    // The member `key` (the first, if it repeats), or nullptr.
    const DataValue *member(const QString &key) const
    {
        for (const auto &[name, value] : members) {
            if (name == key)
                return &value;
        }
        return nullptr;
    }
};

inline DataValue::DataValue(Kind kind, QString text, std::vector<std::pair<QString, DataValue>> members,
                            std::vector<DataValue> items)
    : kind(kind)
    , text(std::move(text))
    , members(std::move(members))
    , items(std::move(items))
{
}

// Is `text` a number as JSON writes it ("-12", "3.5", "1e9"; not "+1", "01", ".5", "0x1F")?
inline bool isJsonNumber(QStringView text)
{
    qsizetype i = 0;
    const qsizetype n = text.size();
    if (i < n && text[i] == u'-')
        ++i;
    if (i >= n || !text[i].isDigit() || text[i].unicode() > 127)
        return false;
    if (text[i] == u'0')
        ++i;
    else
        while (i < n && text[i] >= u'0' && text[i] <= u'9')
            ++i;
    if (i < n && text[i] == u'.') {
        ++i;
        if (i >= n || text[i] < u'0' || text[i] > u'9')
            return false;
        while (i < n && text[i] >= u'0' && text[i] <= u'9')
            ++i;
    }
    if (i < n && (text[i] == u'e' || text[i] == u'E')) {
        ++i;
        if (i < n && (text[i] == u'+' || text[i] == u'-'))
            ++i;
        if (i >= n || text[i] < u'0' || text[i] > u'9')
            return false;
        while (i < n && text[i] >= u'0' && text[i] <= u'9')
            ++i;
    }
    return i == n;
}

// A value written without types (INI values, XML text and attributes): a JSON number or
// true/false becomes one; everything else, also "01234" or "1.0.2", stays text.
inline DataValue plainDataValue(const QString &text)
{
    if (text == QLatin1String("true") || text == QLatin1String("false"))
        return DataValue::boolean(text == QLatin1String("true"));
    if (isJsonNumber(text))
        return DataValue::number(text);
    return DataValue::string(text);
}

struct DataWriteOptions
{
    QByteArray indent = "  ";   // one level
    QByteArray newline = "\n";
};

// What a format plugin hands out through FormatPlugin::extension(kDataConverterExtension) as a
// `const DataConverter *` that stays valid while the format is registered (1.28). w+ joins the
// reader of the document's format with the writer of the chosen one (Language > Convert To).
// Texts are UTF-8 in both directions. `notes` collect what did not survive, in the UI language
// (e.g. "Comments were left out."); `error` says why it failed.
class DataConverter
{
public:
    virtual ~DataConverter() = default;
    virtual bool canRead() const = 0;
    virtual bool canWrite() const = 0;
    // The usual file extension of written files, e.g. "yaml".
    virtual QString fileExtension() const = 0;
    virtual bool read(QByteArrayView text, DataValue &value, QStringList &notes, QString &error) const = 0;
    virtual bool write(const DataValue &value, const DataWriteOptions &options, QByteArray &text, QStringList &notes,
                       QString &error) const = 0;
};

inline constexpr char kDataConverterExtension[] = "org.wplus.DataConverter/1";

} // namespace wplus
