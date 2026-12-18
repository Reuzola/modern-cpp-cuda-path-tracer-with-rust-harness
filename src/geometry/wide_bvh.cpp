#include "pt/geometry/wide_bvh.hpp"
#include "pt/geometry/bvh.hpp"
#include "pt/geometry/bvh_leaf.hpp"
#include "pt/geometry/bvh_node.hpp"
#include "pt/math/constants.hpp"
#include "pt/math/scalar.hpp"
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>

namespace pt {

namespace {

// Lays out the wide node that stands for binary interior node source, then its subtrees, depth first; returns its index.
template <std::size_t Width>
[[nodiscard]] std::uint32_t emit_node(const BvhTopology& binary, std::uint32_t source, int depth, WideBvhTopology<Width>& out) {
    assert(!binary.nodes[source].is_leaf());

    const std::uint32_t index = static_cast<std::uint32_t>(out.nodes.size());
    out.nodes.emplace_back();
    out.max_depth = std::max(out.max_depth, depth);

    std::array<std::uint32_t, Width> frontier{};
    std::size_t size = 2;
    frontier[0] = source + 1;
    frontier[1] = binary.nodes[source].offset;

    // Opens the interior child a ray is likeliest to visit, until the node is full or only leaves remain.
    // Strict comparison: of equal areas the earliest slot opens, so the result is reproducible.
    while (size < Width) {
        std::size_t open = size; // None found
        Float largest = -infinity;
        for (std::size_t k = 0; k < size; ++k) {
            const BvhNode& candidate = binary.nodes[frontier[k]];
            if (candidate.is_leaf()) continue;

            const Float area = candidate.bbox.surface_area();
            if (area > largest) {
                largest = area;
                open = k;
            }
        }
        if (open == size) break;

        const std::uint32_t opened = frontier[open];
        // In place, so the leaves keep the binary tree's depth-first order.
        std::shift_right(frontier.begin() + static_cast<std::ptrdiff_t>(open + 1),
                         frontier.begin() + static_cast<std::ptrdiff_t>(size + 1), 1);
        frontier[open] = opened + 1;
        frontier[open + 1] = binary.nodes[opened].offset;
        ++size;
    }

    // A child's index is known only once its subtree is laid out, and laying it out may reallocate the array: the
    // slot is written after the recursion, through the index.
    for (std::size_t k = 0; k < size; ++k) {
        const BvhNode& child = binary.nodes[frontier[k]];
        const BvhChild ref = child.is_leaf() ? BvhChild::from_leaf(child.leaf())
                                             : BvhChild::from_node(emit_node(binary, frontier[k], depth + 1, out));
        out.nodes[index].set_child(k, child.bbox, ref);
    }
    return index;
}

} // namespace

template <std::size_t Width>
    requires BvhWidth<Width>
[[nodiscard]] WideBvhTopology<Width> collapse_bvh(const BvhTopology& binary) {
    WideBvhTopology<Width> out;
    out.leaf_count = binary.leaf_count;
    out.sah_cost = binary.sah_cost;
    if (binary.empty()) return out;

    out.bounds = binary.bounding_box();
    if (const std::optional<BvhLeaf> leaf = binary.root_leaf()) {
        out.root = BvhChild::from_leaf(*leaf);
        return out;
    }

    assert(binary.nodes.size() <= std::numeric_limits<std::uint32_t>::max());
    out.nodes.reserve(binary.leaf_count - 1); // An upper bound: every wide node takes up one binary interior node at least
    out.root = BvhChild::from_node(emit_node(binary, 0, 0, out));
    return out;
}

template WideBvhTopology<2> collapse_bvh<2>(const BvhTopology&);
template WideBvhTopology<4> collapse_bvh<4>(const BvhTopology&);
template WideBvhTopology<8> collapse_bvh<8>(const BvhTopology&);

} // namespace pt
