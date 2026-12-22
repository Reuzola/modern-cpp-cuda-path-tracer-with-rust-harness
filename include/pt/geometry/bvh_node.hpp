#pragma once
#include "pt/geometry/bvh_leaf.hpp"
#include "pt/geometry/primitive_kind.hpp"
#include "pt/math/aabb.hpp"
#include "pt/math/scalar.hpp"
#include <cassert>
#include <cstdint>
#include <type_traits>

namespace pt {

// One node of the binary tree the SAH build produces, kept only until the collapse turns it into the wide format
// queries walk. Nodes are laid out depth first, which places the left child directly after its parent, so only the
// right child needs a stored index.
struct BvhNode {
    Aabb bbox;
    // Right child index when interior. When leaf, its first slot: in the build's
    // order as built, in its kind's arrays once a tree has laid them out.
    std::uint32_t offset{};
    std::uint16_t count{}; // Primitive count; 0 is what marks the node interior
    PrimitiveKind kind{};  // Leaf only: whose array offset indexes. Sits in what was padding

    [[nodiscard]] constexpr bool is_leaf() const noexcept { return count > 0; }

    // The run a leaf names, as leaf tests take it. Leaf only: an interior node's offset is a child index.
    [[nodiscard]] constexpr BvhLeaf leaf() const noexcept {
        assert(is_leaf());
        return {.offset = offset, .count = count, .kind = kind};
    }
};

// Layout guard: bounds + index data (32B float / 56B double). Short-lived, but the collapse holds a whole tree of
// them next to the wide one, so their size is part of the build's peak footprint.
static_assert(sizeof(BvhNode) == 6 * sizeof(Float) + 8);

// A leaf hands its count over whole, so the node's field is exactly as wide as the run's.
static_assert(std::is_same_v<decltype(BvhNode::count), decltype(BvhLeaf::count)>);

} // namespace pt
