#include "core/YamlReader.h"

#include <wplus/YamlValue.h>

#include <QJsonArray>
#include <QJsonObject>

namespace wplus {

namespace {

QJsonValue toJson(const DataValue &value)
{
    switch (value.kind) {
    case DataValue::Kind::Null:
        return QJsonValue(QJsonValue::Null);
    case DataValue::Kind::Bool:
        return value.text == QLatin1String("true");
    case DataValue::Kind::Number:
        return value.text.toDouble();
    case DataValue::Kind::String:
        return value.text;
    case DataValue::Kind::Object: {
        QJsonObject object;
        for (const auto &[key, member] : value.members)
            object.insert(key, toJson(member));
        return object;
    }
    case DataValue::Kind::Array: {
        QJsonArray array;
        for (const DataValue &item : value.items)
            array.append(toJson(item));
        return array;
    }
    }
    return {};
}

} // namespace

// The reader is shared with the YAML plugin (wplus/YamlValue.h).
QJsonValue readYaml(const QByteArray &text, QString *error)
{
    DataValue value;
    if (!YamlValue::read(text, value, error))
        return QJsonValue(QJsonValue::Null);
    return toJson(value);
}

} // namespace wplus
