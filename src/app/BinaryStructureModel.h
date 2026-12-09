#pragma once

#include <wplus/PluginApi.h>

#include <QAbstractItemModel>

#include <memory>
#include <vector>

namespace wplus {

// The whole structure of a binary file (BinaryStructure::regions) as a tree for the data
// inspector: sections with their parts, fields with their values. Built in one pass over the
// regions (child lists in three flat arrays, no item objects), so even a structure with
// 200,000 parts is ready at once; the view creates rows only for what it shows.
class BinaryStructureModel : public QAbstractItemModel
{
    Q_OBJECT

public:
    explicit BinaryStructureModel(QObject *parent = nullptr);

    // Another structure resets the model; the same one changes nothing.
    void setStructure(std::shared_ptr<const BinaryStructure> structure);
    const std::shared_ptr<const BinaryStructure> &structure() const { return m_structure; }

    QModelIndex indexOf(int region) const; // invalid for -1 or an unknown region
    int regionOf(const QModelIndex &index) const; // -1 for an invalid index
    const BinaryRegion *regionAt(const QModelIndex &index) const;
    // A region's row text: "name = value (type)" for fields, the name for sections.
    static QString text(const BinaryRegion &region);

    QModelIndex index(int row, int column, const QModelIndex &parent = {}) const override;
    QModelIndex parent(const QModelIndex &child) const override;
    int rowCount(const QModelIndex &parent = {}) const override;
    int columnCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;

private:
    int parentOf(int region) const; // -1: a top-level region
    int slotOf(const QModelIndex &parent) const; // the parent's slot in m_childStart

    std::shared_ptr<const BinaryStructure> m_structure;
    // The children of region i are m_children[m_childStart[i] .. m_childStart[i + 1]); the
    // top-level regions use slot n (the number of regions). m_row[i]: i's row in its parent.
    std::vector<int> m_childStart;
    std::vector<int> m_children;
    std::vector<int> m_row;
};

} // namespace wplus
