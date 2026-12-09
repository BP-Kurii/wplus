#pragma once

#include <wplus/PluginApi.h>

#include <vector>

namespace wplus {

// The children of every node of a structure tree, in document order, as one array (CSR):
// built in O(n) for tools that walk the tree (StructureQuery, KeySort). Index -1 is the
// virtual root above the top-level nodes.
class StructureChildren
{
public:
    explicit StructureChildren(const std::vector<StructureNode> &nodes)
    {
        const size_t n = nodes.size();
        m_start.assign(n + 2, 0);
        for (const StructureNode &node : nodes)
            ++m_start[size_t(node.parent + 1) + 1];
        for (size_t i = 1; i < m_start.size(); ++i)
            m_start[i] += m_start[i - 1];
        m_children.resize(n);
        std::vector<int> fill(m_start.begin(), m_start.end() - 1);
        for (size_t i = 0; i < n; ++i)
            m_children[size_t(fill[size_t(nodes[i].parent + 1)]++)] = int(i);
    }

    // The children of `node` (-1: the top-level nodes): [begin(), end()).
    const int *begin(int node) const { return m_children.data() + m_start[size_t(node + 1)]; }
    const int *end(int node) const { return m_children.data() + m_start[size_t(node + 2)]; }
    int count(int node) const { return m_start[size_t(node + 2)] - m_start[size_t(node + 1)]; }

private:
    std::vector<int> m_start;    // per node + 1: where its children begin in m_children
    std::vector<int> m_children; // node indexes
};

} // namespace wplus
