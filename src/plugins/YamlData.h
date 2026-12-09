#pragma once

#include <wplus/PluginApi.h>

namespace wplus {

// YAML for Language > Convert To: reads with the shared reader (wplus/YamlValue.h),
// writes block style; texts are quoted only when they would read back as something else.
class YamlDataConverter : public DataConverter
{
public:
    bool canRead() const override { return true; }
    bool canWrite() const override { return true; }
    QString fileExtension() const override { return QStringLiteral("yaml"); }
    bool read(QByteArrayView text, DataValue &value, QStringList &notes, QString &error) const override;
    bool write(const DataValue &value, const DataWriteOptions &options, QByteArray &text, QStringList &notes,
               QString &error) const override;
    // A text as a YAML value: plain when it reads back the same, else in double quotes.
    static QByteArray scalarText(const QString &text);
};

} // namespace wplus
