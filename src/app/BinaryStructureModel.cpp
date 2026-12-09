#include "BinaryStructureModel.h"

#include <algorithm>
#include <climits>

namespace wplus {

namespace {

QString hex(qint64 offset)
{
    return QStringLiteral("0x") + QString::number(offset, 16).toUpper();
}

} // namespace

BinaryStructureModel::BinaryStructureModel(QObject *parent)
    : QAbstractItemModel(parent)
{
}

void BinaryStructureModel::setStructure(std::shared_ptr<const BinaryStructure> structure)
{
    if (structure == m_structure)
        return;
    beginResetModel();
    m_structure = std::move(structure);
    m_childStart.clear();
    m_children.clear();
    m_row.clear();
    if (m_structure) {
        const auto &regions = m_structure->regions;
        const int n = int(regions.size());
        // Count the children of each parent (slot n: the top level), then place them in order.
        m_childStart.assign(size_t(n) + 2, 0);
        for (int i = 0; i < n; ++i)
            ++m_childStart[size_t(parentOf(i) < 0 ? n : parentOf(i)) + 1];
        for (int slot = 0; slot <= n; ++slot)
            m_childStart[size_t(slot) + 1] += m_childStart[size_t(slot)];
        m_children.resize(size_t(n));
        m_row.resize(size_t(n));
        std::vector<int> filled(size_t(n) + 1, 0);
        for (int i = 0; i < n; ++i) {
            const int slot = parentOf(i) < 0 ? n : parentOf(i);
            m_row[size_t(i)] = filled[size_t(slot)]++;
            m_children[size_t(m_childStart[size_t(slot)] + m_row[size_t(i)])] = i;
        }
    }
    endResetModel();
}

int BinaryStructureModel::parentOf(int region) const
{
    const int parent = m_structure->regions[size_t(region)].parent;
    // Parents come first; anything else would loop, so it counts as top level.
    return parent >= 0 && parent < region ? parent : -1;
}

int BinaryStructureModel::slotOf(const QModelIndex &parent) const
{
    return parent.isValid() ? regionOf(parent) : int(m_childStart.size()) - 2;
}

QModelIndex BinaryStructureModel::indexOf(int region) const
{
    if (!m_structure || region < 0 || region >= int(m_row.size()))
        return {};
    return createIndex(m_row[size_t(region)], 0, quintptr(region) + 1);
}

int BinaryStructureModel::regionOf(const QModelIndex &index) const
{
    return index.isValid() && index.model() == this ? int(index.internalId()) - 1 : -1;
}

const BinaryRegion *BinaryStructureModel::regionAt(const QModelIndex &index) const
{
    const int region = regionOf(index);
    return region >= 0 && m_structure ? &m_structure->regions[size_t(region)] : nullptr;
}

QString BinaryStructureModel::text(const BinaryRegion &region)
{
    if (!region.field)
        return region.name;
    QString text = region.name;
    if (!region.value.isEmpty())
        text += QStringLiteral(" = ") + region.value;
    if (!region.type.isEmpty())
        text += QStringLiteral(" (") + region.type + QLatin1Char(')');
    return text;
}

QModelIndex BinaryStructureModel::index(int row, int column, const QModelIndex &parent) const
{
    if (!m_structure || column != 0 || row < 0 || row >= rowCount(parent))
        return {};
    const int slot = slotOf(parent);
    return createIndex(row, 0, quintptr(m_children[size_t(m_childStart[size_t(slot)] + row)]) + 1);
}

QModelIndex BinaryStructureModel::parent(const QModelIndex &child) const
{
    const int region = regionOf(child);
    return region < 0 ? QModelIndex() : indexOf(parentOf(region));
}

int BinaryStructureModel::rowCount(const QModelIndex &parent) const
{
    if (!m_structure || parent.column() > 0)
        return 0;
    const int slot = slotOf(parent);
    return slot < 0 ? 0 : m_childStart[size_t(slot) + 1] - m_childStart[size_t(slot)];
}

int BinaryStructureModel::columnCount(const QModelIndex &) const
{
    return 1;
}

QVariant BinaryStructureModel::data(const QModelIndex &index, int role) const
{
    const BinaryRegion *region = regionAt(index);
    if (!region)
        return {};
    switch (role) {
    case Qt::DisplayRole:
        return text(*region);
    case Qt::ToolTipRole:
        return tr("%1\nOffset %2 to %3 (%n byte(s))", nullptr, int(std::min<qint64>(region->end - region->start, INT_MAX)))
            .arg(text(*region), hex(region->start), hex(region->end));
    default:
        return {};
    }
}

} // namespace wplus
