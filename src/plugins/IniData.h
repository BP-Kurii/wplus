#pragma once

#include <wplus/PluginApi.h>

namespace wplus {

// INI for Language > Convert To. Reading: keys before the first section at the top,
// each [section] an object (its name as written); values as numbers or true/false when they
// look like them (not "01234"), quotes removed. Writing: top-level values first, then a
// section per object; deeper objects become dotted sections ([db.main]), lists key[0]=...
class IniDataConverter : public DataConverter
{
public:
    bool canRead() const override { return true; }
    bool canWrite() const override { return true; }
    QString fileExtension() const override { return QStringLiteral("ini"); }
    bool read(QByteArrayView text, DataValue &value, QStringList &notes, QString &error) const override;
    bool write(const DataValue &value, const DataWriteOptions &options, QByteArray &text, QStringList &notes,
               QString &error) const override;
};

} // namespace wplus
