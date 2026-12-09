#pragma once

#include "editor/wplus_editor_export.h"

#include <wplus/PluginApi.h>

#include <QObject>

#include <vector>

namespace wplus {

// All file formats registered by plugins. Picks the format of a file
// from its name and first bytes.
class WPLUS_EDITOR_EXPORT FormatRegistry : public QObject
{
    Q_OBJECT

public:
    using QObject::QObject;

    void add(FormatPlugin *format);
    void remove(FormatPlugin *format);
    const std::vector<FormatPlugin *> &formats() const { return m_formats; }

    // The format with the highest detect() score, or nullptr (plain text).
    FormatPlugin *formatFor(const QString &fileName, QByteArrayView head) const;
    // The format with this id, or nullptr.
    FormatPlugin *format(const QString &formatId) const;
    // What a format reads and writes for Language > Convert To (1.28), or nullptr.
    static const DataConverter *dataConverter(FormatPlugin *format);

    // Binary formats.
    void addBinary(BinaryFormat *format);
    void removeBinary(BinaryFormat *format);
    const std::vector<BinaryFormat *> &binaryFormats() const { return m_binaryFormats; }
    BinaryFormat *binaryFormatFor(const QString &fileName, QByteArrayView head) const;

signals:
    void changed(); // a format was added or removed

private:
    std::vector<FormatPlugin *> m_formats;
    std::vector<BinaryFormat *> m_binaryFormats;
};

} // namespace wplus
