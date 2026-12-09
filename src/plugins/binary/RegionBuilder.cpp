#include "RegionBuilder.h"

#include <algorithm>
#include <numeric>

namespace wplus::binary {

QByteArray RegionBuilder::bytes(qint64 offset, qint64 length) const
{
    if (offset < 0 || offset >= m_size || length <= 0)
        return {};
    return m_read(offset, std::min(length, m_size - offset));
}

quint64 RegionBuilder::number(qint64 offset, int count, bool bigEndian) const
{
    const QByteArray data = bytes(offset, count);
    if (data.size() < count)
        return 0;
    quint64 value = 0;
    for (int i = 0; i < count; ++i)
        value = (value << 8) | quint8(data[bigEndian ? i : count - 1 - i]);
    return value;
}

int RegionBuilder::section(const QString &name, BinaryCategory category, qint64 start, qint64 end, int parent)
{
    BinaryRegion region;
    region.name = name;
    region.category = category;
    region.start = std::clamp<qint64>(start, 0, m_size);
    region.end = std::clamp<qint64>(end, region.start, m_size);
    region.parent = parent;
    m_structure.regions.push_back(region);
    return int(m_structure.regions.size()) - 1;
}

bool RegionBuilder::beforeWindow(int section, qint64 end) const
{
    if (m_from <= 0 || end > m_from || section < 0)
        return false;
    // A part found elsewhere (a "root" section) may lie in the window.
    for (size_t i = size_t(section) + 1; i < m_structure.regions.size(); ++i)
        if (m_structure.regions[i].end > m_from)
            return false;
    return true;
}

void RegionBuilder::markerField(const QString &name, qint64 start, qint64 length, int parent)
{
    const qint64 from = m_from;
    m_from = 0;
    bytesField(name, start, length, parent);
    m_from = from;
}

int RegionBuilder::field(const QString &name, const QString &type, const QString &value, qint64 start, qint64 length, int parent)
{
    if (start < m_from)
        return -1;
    BinaryRegion region;
    region.name = name;
    region.field = true;
    region.type = type;
    region.value = value;
    region.start = std::clamp<qint64>(start, 0, m_size);
    region.end = std::clamp<qint64>(start + std::max<qint64>(0, length), region.start, m_size);
    region.parent = parent;
    if (parent >= 0)
        region.category = m_structure.regions[size_t(parent)].category;
    m_structure.regions.push_back(region);
    return int(m_structure.regions.size()) - 1;
}

QString RegionBuilder::typeName(int count, bool bigEndian, bool isSigned)
{
    QString type = (isSigned ? QStringLiteral("Int") : QStringLiteral("UInt")) + QString::number(count * 8);
    if (count > 1)
        type += bigEndian ? QStringLiteral(" BE") : QStringLiteral(" LE");
    return type;
}

QString RegionBuilder::numberText(quint64 value, int count, bool isSigned)
{
    if (isSigned && count < 8) {
        const int shift = 64 - 8 * count;
        return QString::number(qint64(value << shift) >> shift);
    }
    if (isSigned)
        return QString::number(qint64(value));
    if (value < 10)
        return QString::number(value);
    return QStringLiteral("%1 (0x%2)").arg(value).arg(QString::number(value, 16).toUpper());
}

quint64 RegionBuilder::numberField(const QString &name, qint64 offset, int count, bool bigEndian, int parent,
                                   bool isSigned, const QString &meaning)
{
    const quint64 value = number(offset, count, bigEndian);
    QString text = numberText(value, count, isSigned);
    if (!meaning.isEmpty())
        text += QStringLiteral(" = ") + meaning;
    field(name, typeName(count, bigEndian, isSigned), text, offset, count, parent);
    return value;
}

QString RegionBuilder::textField(const QString &name, qint64 offset, qint64 length, int parent)
{
    const QByteArray data = bytes(offset, length);
    QByteArray shown = data;
    while (shown.endsWith('\0'))
        shown.chop(1);
    QString text;
    for (const char c : shown)
        text += quint8(c) >= 0x20 && quint8(c) < 0x7F ? QChar(c) : QChar(0xB7); // "·" for other bytes
    field(name, QStringLiteral("ASCII[%1]").arg(length), text, offset, length, parent);
    return text;
}

void RegionBuilder::bytesField(const QString &name, qint64 offset, qint64 length, int parent)
{
    const QByteArray data = bytes(offset, std::min<qint64>(length, 16));
    QString text = QString::fromLatin1(data.toHex(' ').toUpper());
    if (length > 16)
        text += QStringLiteral(" …");
    field(name, QStringLiteral("Bytes[%1]").arg(length), text, offset, length, parent);
}

void RegionBuilder::setEnd(int region, qint64 end)
{
    BinaryRegion &r = m_structure.regions[size_t(region)];
    r.end = std::clamp<qint64>(end, r.start, m_size);
}

void RegionBuilder::setName(int region, const QString &name)
{
    m_structure.regions[size_t(region)].name = name;
}

void RegionBuilder::setDetails(int region, std::vector<std::pair<QString, QString>> details)
{
    if (region >= 0 && size_t(region) < m_structure.regions.size())
        m_structure.regions[size_t(region)].details = std::move(details);
}

void RegionBuilder::setCategory(int region, BinaryCategory category)
{
    m_structure.regions[size_t(region)].category = category;
}

BinaryStructure RegionBuilder::finish()
{
    auto &regions = m_structure.regions;
    // Depth first, so a parent stays before a child that starts at the same byte.
    std::vector<int> depth(regions.size(), 0);
    for (size_t i = 0; i < regions.size(); ++i)
        depth[i] = regions[i].parent >= 0 ? depth[size_t(regions[i].parent)] + 1 : 0;
    std::vector<int> order(regions.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        if (regions[size_t(a)].start != regions[size_t(b)].start)
            return regions[size_t(a)].start < regions[size_t(b)].start;
        return depth[size_t(a)] < depth[size_t(b)];
    });
    std::vector<int> position(regions.size());
    for (size_t k = 0; k < order.size(); ++k)
        position[size_t(order[k])] = int(k);
    BinaryStructure sorted;
    sorted.regions.reserve(regions.size());
    for (const int index : order) {
        BinaryRegion region = regions[size_t(index)];
        if (region.parent >= 0)
            region.parent = position[size_t(region.parent)];
        sorted.regions.push_back(std::move(region));
    }
    return sorted;
}

} // namespace wplus::binary
