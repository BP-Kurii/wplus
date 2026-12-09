#pragma once

#include <wplus/PluginApi.h>

namespace wplus {

// XML for Language > Convert To. Reading: the root element becomes {"name": ...};
// an element without attributes and children becomes its text (numbers and true/false as
// such, empty: null); attributes become normal keys (user's choice), text next to them or to
// children the key "value"; repeated elements become a list. Writing: every key becomes an
// element, a list repeats the element; several top-level keys go into <root>.
class XmlDataConverter : public DataConverter
{
public:
    bool canRead() const override { return true; }
    bool canWrite() const override { return true; }
    QString fileExtension() const override { return QStringLiteral("xml"); }
    bool read(QByteArrayView text, DataValue &value, QStringList &notes, QString &error) const override;
    bool write(const DataValue &value, const DataWriteOptions &options, QByteArray &text, QStringList &notes,
               QString &error) const override;
    // A valid XML element name for `key` ("first name" -> "first_name", "1st" -> "_1st").
    static QString elementName(const QString &key);
};

} // namespace wplus
