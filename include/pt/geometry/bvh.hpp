#pragma once
#include "pt/geometry/bvh_leaf.hpp"
#include "pt/geometry/bvh_node.hpp"
#include "pt/geometry/primitive_kind.hpp"
#include "pt/math/aabb.hpp"
#include "pt/math/scalar.hpp"
#include "pt/util/unreachable.hpp"
#include <algorithm>
#include <cassert>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace pt {

// Deepest node any tree may have; the root is depth 0. The builder never exceeds it, and a collapse only makes a
// tree shallower, so it sizes the traversal stack - (width - 1) deferred children per level - for any input.
inline constexpr int bvh_max_depth = 64;

// Most bins one split is chosen from. They live in a fixed array, so evaluating a split allocates nothing.
inline constexpr int bvh_max_bin_count = 32;

// Most primitives one leaf can name: the width of BvhLeaf::count.
inline constexpr int bvh_max_leaf_size = std::numeric_limits<decltype(BvhLeaf::count)>::max();

// What testing one primitive of each kind costs, in the units of traversal_cost. An instance's figure is
// the toll for entering it - moving the ray into its space - and leaves out the tree behind it.
// The defaults were measured on the benchmark scenes by scripts/sweep-bvh.sh, in eight-wide trees with a vector node
// test and scalar primitive tests. A quad is the dearest: at one visit a closed room kept its walls in one leaf and
// rendered a sixth slower. A sphere stays under one visit: at one, overlapping spheres were split for nothing. The
// triangle's and the instance's prices moved the average by less than half a percent either way. Faster kernels and
// another width move these figures, so the sweep is rerun when either changes.
struct PrimitiveCosts {
    Float sphere{0.75_f};
    Float quad{2.0_f};
    Float triangle{1.0_f};
    Float instance{4.0_f};

    [[nodiscard]] constexpr Float of(PrimitiveKind kind) const noexcept {
        switch (kind) {
        case PrimitiveKind::sphere:
            return sphere;
        case PrimitiveKind::quad:
            return quad;
        case PrimitiveKind::triangle:
            return triangle;
        case PrimitiveKind::instance:
            return instance;
        }
        unreachable();
    }
};

// Binned SAH build parameters. The costs decide the tree's shape; the integer fields bound it.
// Integer fields are clamped: bin_count in [2, bvh_max_bin_count], max_leaf_size in [1, bvh_max_leaf_size], depth_limit in [1, bvh_max_depth].
struct BvhBuildSettings {
    Float traversal_cost{1.0_f};
    PrimitiveCosts intersection_cost{}; // The table a level prices its primitives by; the topology build reads only the prices it is handed
    int bin_count{12};                  // 16 to 32 measured within noise of 12 in four-wide trees, at up to 30% more build time
    int max_leaf_size{8};               // Binds only once primitives cost no more than a node visit; past it a leaf is not representable

    // Cap on node depth. A node that could no longer afford an SAH split under it is halved instead,
    // so a tree over n primitives is at most max(depth_limit, ceil(log2 n)) deep.
    int depth_limit{bvh_max_depth};
};

// The tree without its primitives: what a build produces, and what a collapse turns into the tree traversal walks.
// Its owner keeps the primitives in the build's order, which is what lets a leaf's (offset, count) name a run.
struct BvhTopology {
    std::vector<BvhNode> nodes; // Depth first; nodes[0] is the root when non-empty
    std::size_t leaf_count{};
    int max_depth{};
    Float sah_cost{}; // What the model expects a ray entering the root to pay below its box test; 0 when empty

    // Whether the tree holds no primitive. Asked here rather than read off `nodes`: a format that keeps its
    // leaves in their parents holds no node at all for a tree that is one leaf.
    [[nodiscard]] bool empty() const noexcept { return nodes.empty(); }

    // Root bounds, or an empty box when the tree is empty.
    [[nodiscard]] Aabb bounding_box() const noexcept { return nodes.empty() ? Aabb() : nodes.front().bbox; }

    // The run the whole tree is when it is a single leaf; nothing otherwise, an empty tree included.
    [[nodiscard]] std::optional<BvhLeaf> root_leaf() const noexcept {
        if (nodes.empty() || !nodes.front().is_leaf()) return std::nullopt;
        return nodes.front().leaf();
    }
};

// What the statistics read off a tree, in whichever format it was built: nodes stored, leaves, depth.
template <typename T>
concept RecordableBvh = requires(const T& tree) {
    { tree.nodes.size() } -> std::convertible_to<std::size_t>;
    { tree.leaf_count } -> std::convertible_to<std::size_t>;
    { tree.max_depth } -> std::convertible_to<int>;
};

// Scene-wide BVH statistics accumulated across all meshes, groups, and root trees.
struct BvhStats {
    std::size_t bvh_count{};               // Trees folded in so far
    std::size_t node_count{};              // Nodes stored, summed over all trees: a format that keeps leaves in their parents stores none for them
    std::size_t leaf_count{};              // Leaves, summed over all trees
    int max_depth{};                       // Deepest node of any tree (each tree's root is depth 0)
    std::chrono::nanoseconds build_time{}; // Summed over all trees; integer ns, so lossless

    // Folds one finished tree in. Counts add across trees; depth is the deepest of any.
    template <RecordableBvh Tree>
    void record(const Tree& tree, std::chrono::nanoseconds time) noexcept {
        build_time += time;
        ++bvh_count;
        node_count += tree.nodes.size();
        leaf_count += tree.leaf_count;
        max_depth = std::max(max_depth, tree.max_depth);
    }
};

struct BvhBuildResult {
    BvhTopology topology;
    std::vector<std::uint32_t> primitive_order; // Leaf slot k holds input primitive primitive_order[k]
};

/// Builds a binned SAH tree over primitives known by their bounds, kind and price: entry i of every span is
/// primitive i, and primitive_costs[i] is what testing it costs. No leaf mixes kinds, and each records the one
/// it holds. Kinds are labels here, only ever compared, and nothing is priced by kind: the caller does that.
/// The result names no primitive type; the caller lays its primitives out in primitive_order.
[[nodiscard]] BvhBuildResult build_bvh_topology(std::span<const Aabb> primitive_bounds, std::span<const PrimitiveKind> primitive_kinds,
                                                std::span<const Float> primitive_costs, const BvhBuildSettings& settings = {});

/// The same build with every primitive priced by its kind, from settings.intersection_cost.
[[nodiscard]] BvhBuildResult build_bvh_topology(std::span<const Aabb> primitive_bounds, std::span<const PrimitiveKind> primitive_kinds,
                                                const BvhBuildSettings& settings = {});

/// The same build over primitives that are all of one kind.
[[nodiscard]] BvhBuildResult build_bvh_topology(std::span<const Aabb> primitive_bounds, PrimitiveKind kind,
                                                const BvhBuildSettings& settings = {});

/// Points every leaf at its run in its own kind's arrays. A build numbers slots across all kinds; once its
/// primitives are laid out kind by kind in leaf order, `kind_slot[k]` is where the k-th landed within its kind.
void rebase_leaf_offsets(BvhTopology& topology, std::span<const std::uint32_t> kind_slot) noexcept;

} // namespace pt
