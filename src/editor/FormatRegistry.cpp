#include "FormatRegistry.h"

#include <algorithm>

namespace wplus {

void FormatRegistry::add(FormatPlugin *format)
{
    if (!format || std::find(m_formats.begin(), m_formats.end(), format) != m_formats.end())
        return;
    m_formats.push_back(format);
    emit changed();
}

void FormatRegistry::remove(FormatPlugin *format)
{
    const auto it = std::find(m_formats.begin(), m_formats.end(), format);
    if (it == m_formats.end())
        return;
    m_formats.erase(it);
    emit changed();
}

FormatPlugin *FormatRegistry::format(const QString &formatId) const
{
    for (FormatPlugin *format : m_formats) {
        if (format->formatId() == formatId)
            return format;
    }
    return nullptr;
}

const DataConverter *FormatRegistry::dataConverter(FormatPlugin *format)
{
    return format ? static_cast<const DataConverter *>(format->extension(kDataConverterExtension)) : nullptr;
}

FormatPlugin *FormatRegistry::formatFor(const QString &fileName, QByteArrayView head) const
{
    FormatPlugin *best = nullptr;
    int bestScore = 0;
    for (FormatPlugin *format : m_formats) {
        const int score = format->detect(fileName, head);
        if (score > bestScore) {
            best = format;
            bestScore = score;
        }
    }
    return best;
}

void FormatRegistry::addBinary(BinaryFormat *format)
{
    if (std::find(m_binaryFormats.begin(), m_binaryFormats.end(), format) != m_binaryFormats.end())
        return;
    m_binaryFormats.push_back(format);
    emit changed();
}

void FormatRegistry::removeBinary(BinaryFormat *format)
{
    const auto it = std::find(m_binaryFormats.begin(), m_binaryFormats.end(), format);
    if (it == m_binaryFormats.end())
        return;
    m_binaryFormats.erase(it);
    emit changed();
}

BinaryFormat *FormatRegistry::binaryFormatFor(const QString &fileName, QByteArrayView head) const
{
    BinaryFormat *best = nullptr;
    int bestScore = 0;
    for (BinaryFormat *format : m_binaryFormats) {
        const int score = format->detect(fileName, head);
        if (score > bestScore) {
            best = format;
            bestScore = score;
        }
    }
    return best;
}

} // namespace wplus
