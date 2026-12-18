#pragma once
#include "pt/geometry/bvh_leaf.hpp"
#include "pt/geometry/bvh_node.hpp"
#include "pt/geometry/primitive_kind.hpp"
#include "pt/math/aabb.hpp"
#include "pt/math/interval.hpp"
#include "pt/math/ray.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include "pt/util/stats.hpp"
#include "pt/util/unreachable.hpp"
#include <array>
#include <cassert>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <type_traits>
#include <vector>

namespace pt {

namespace detail {

// A deferred far child, already box-tested by its parent. `t_enter` is geometric and never changes,
// so a single comparison against the narrowed `closest` reproduces the full slab test's verdict.
// No member initializers, unlike everywhere else: they would make the traversal stack zero itself on
// every query, and every entry is written by a push before a pop reads it.
struct TraversalEntry {
    std::uint32_t index;
    Float t_enter;
};

static_assert(std::is_trivially_default_constructible_v<TraversalEntry>);

} // namespace detail

// Deepest node any tree may have; the root is depth 0. It sizes the traversal stack, which holds at
// most one deferred child per level, and the builder never exceeds it, so no input can overflow it.
inline constexpr int bvh_max_depth = 64;

// Most bins one split is chosen from. They live in a fixed array, so evaluating a split allocates nothing.
inline constexpr int bvh_max_bin_count = 32;

// Children per interior node of every tree a query walks: the branching factor the benchmark record reports.
inline constexpr std::size_t bvh_width = 2;

// Most primitives one leaf can name: the width of BvhLeaf::count.
inline constexpr int bvh_max_leaf_size = std::numeric_limits<decltype(BvhLeaf::count)>::max();

// What testing one primitive of each kind costs, in the units of traversal_cost. An instance's figure is
// the toll for entering it - moving the ray into its space - and leaves out the tree behind it.
// The defaults were measured on the benchmark scenes with today's scalar kernels by scripts/sweep-bvh.sh: one
// node visit per primitive test, four per instance entry. Cheaper primitives won on average but lost a mixed scene
// by more than the noise. Faster kernels move these figures, so the sweep is rerun when the kernels change.
struct PrimitiveCosts {
    Float sphere{1.0_f};
    Float quad{1.0_f};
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
    int bin_count{12};
    int max_leaf_size{8}; // Binds only once primitives cost no more than a node visit; past it a leaf is not representable

    // Cap on node depth. A node that could no longer afford an SAH split under it is halved instead,
    // so a tree over n primitives is at most max(depth_limit, ceil(log2 n)) deep.
    int depth_limit{bvh_max_depth};
};

// The tree without its primitives: what a build produces and traversal walks. Its owner keeps the
// primitives in the build's order, which is what lets a leaf's (offset, count) name a contiguous run.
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

// Scene-wide BVH statistics accumulated across all meshes, groups, and root trees.
struct BvhStats {
    std::size_t bvh_count{};               // Trees folded in so far
    std::size_t node_count{};              // Interior and leaf nodes, summed over all trees
    std::size_t leaf_count{};              // Leaf nodes, summed over all trees
    int max_depth{};                       // Deepest node of any tree (each tree's root is depth 0)
    std::chrono::nanoseconds build_time{}; // Summed over all trees; integer ns, so lossless

    // Folds one finished tree in. Counts add across trees; depth is the deepest of any.
    void record(const BvhTopology& topology, std::chrono::nanoseconds time) noexcept;
};

struct BvhBuildResult {
    BvhTopology topology;
    std::vector<std::uint32_t> primitive_order; // Leaf slot k holds input primitive primitive_order[k]
};

// A leaf test: handed the run a leaf names and the interval still open, it reports the nearest hit it found
// inside that interval, or nothing. What a hit records is the test's own business; traversal only narrows by t.
template <typename F>
concept BvhLeafTest = std::invocable<F&, const BvhLeaf&, const Interval&> &&
                      std::same_as<std::invoke_result_t<F&, const BvhLeaf&, const Interval&>, std::optional<Float>>;

// Iterative, distance-ordered traversal. The near child is descended into directly and the far one
// is deferred with its entry distance, so a hit found in the near subtree can reject it later with a
// single comparison instead of a repeated slab test. Shared by every tree; only the leaf differs.
// Returns the nearest distance a leaf reported, or nothing: a caller one level up narrows by it.
template <BvhLeafTest LeafTest>
[[nodiscard]] std::optional<Float> bvh_closest_hit(const BvhTopology& topology, const Ray& r, const Interval& ray_t, LeafTest leaf_test) {
    // The node test widens its bounds for distances ahead of the origin only: a query that reached
    // behind it could lose a box there.
    assert(ray_t.min >= 0);
    const std::span<const BvhNode> nodes = topology.nodes;
    if (nodes.empty()) return std::nullopt;

    // Divided once per query, not once per node. It must live here rather than in Ray: a bottom-level tree is
    // walked with the ray moved into its instance's space, which has a direction of its own.
    const Vec3 inv_dir(1.0_f / r.direction().x(), 1.0_f / r.direction().y(), 1.0_f / r.direction().z());
    Float closest{ray_t.max}; // Narrowing upper bound; the parameter the recursion used to carry
    bool is_hit{false};

    // Tested outside the loop to establish the invariant the body relies on: `current` always names a
    // node whose box has already been tested and passed.
    count_node_test();
    if (!nodes[0].bbox.intersect(r.origin(), inv_dir, Interval(ray_t.min, closest))) return std::nullopt;

    // Fixed size and local: hit() is const and will be shared across threads, so no traversal state
    // may live in the object. Capacity is guaranteed by the builder's depth cap, bvh_max_depth.
    // Left uninitialized on purpose - no braces - so a query does not pay for clearing it.
    std::array<detail::TraversalEntry, bvh_max_depth> stack; // NOLINT(cppcoreguidelines-pro-type-member-init)
    std::size_t stack_size{};
    std::uint32_t current{};

    while (true) {
        count_node_visit(); // One step per node read, a leaf as much as an interior node: the node array is touched either way
        const BvhNode& node = nodes[current];
        if (node.is_leaf()) {
            // The whole leaf is the test's to consume; then fall through to the pop step.
            if (const std::optional<Float> t = leaf_test(node.leaf(), Interval(ray_t.min, closest))) {
                is_hit = true;
                closest = *t;
            }
        } else { // interior branch
            // Left child is implicit at index + 1 (depth-first layout); the right index is what the node stores.
            const std::uint32_t left = current + 1;
            const std::uint32_t right = node.offset;

            count_node_test();
            const std::optional<Float> t_left = nodes[left].bbox.intersect(r.origin(), inv_dir, Interval(ray_t.min, closest));
            count_node_test();
            const std::optional<Float> t_right = nodes[right].bbox.intersect(r.origin(), inv_dir, Interval(ray_t.min, closest));

            if (t_left && t_right) {
                // Ties go left, matching the build's ordering and keeping the traversal deterministic.
                const bool left_is_near = *t_left <= *t_right;
                const std::uint32_t near_child = left_is_near ? left : right;
                const std::uint32_t far_child = left_is_near ? right : left;
                const Float far_t = left_is_near ? *t_right : *t_left;

                current = near_child;
                stack[stack_size++] = {.index = far_child, .t_enter = far_t};
                continue;
            }
            if (t_left) {
                current = left;
                continue;
            }
            if (t_right) {
                current = right;
                continue;
            }
        }

        // Pops until an entry survives the narrowed bound. More than one can have gone stale, since every
        // hit since they were pushed lowered `closest`.
        bool found{false};
        while (stack_size > 0) {
            const detail::TraversalEntry entry = stack[--stack_size];
            if (entry.t_enter <= closest) {
                current = entry.index;
                found = true;
                break;
            }
        }

        if (!found) return is_hit ? std::optional<Float>(closest) : std::nullopt;
    }
}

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
