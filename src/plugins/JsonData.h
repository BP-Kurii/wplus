#pragma once

#include <wplus/PluginApi.h>

namespace wplus {

// JSON for Language > Convert To: reads JSON (also with comments and trailing commas,
// which are left out) keeping the order of keys and numbers as written; writes it indented.
class JsonDataConverter : public DataConverter
{
public:
    bool canRead() const override { return true; }
    bool canWrite() const override { return true; }
    QString fileExtension() const override { return QStringLiteral("json"); }
    bool read(QByteArrayView text, DataValue &value, QStringList &notes, QString &error) const override;
    bool write(const DataValue &value, const DataWriteOptions &options, QByteArray &text, QStringList &notes,
               QString &error) const override;
    // A string as JSON ("a\"b"), also for other writers.
    static QByteArray quoted(const QString &text);
};

} // namespace wplus
