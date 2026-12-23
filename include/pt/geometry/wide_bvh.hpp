#pragma once
#include "pt/geometry/bvh.hpp"
#include "pt/geometry/bvh_leaf.hpp"
#include "pt/geometry/primitive_kind.hpp"
#include "pt/math/aabb.hpp"
#include "pt/math/constants.hpp"
#include "pt/math/interval.hpp"
#include "pt/math/ray.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include "pt/util/cache_line.hpp"
#include "pt/util/stats.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <type_traits>
#include <vector>

namespace pt {

// Widths a wide tree is built for: 2 is the binary tree with its leaves folded
// into their parents, 4 and 8 the float lanes of 128- and 256-bit vector registers.
template <std::size_t Width>
concept BvhWidth = Width == 2 || Width == 4 || Width == 8;

#ifndef PT_BVH_WIDTH
#error "PT_BVH_WIDTH comes from the build: CMake defines it on pathtracer_core"
#endif

// The width every scene tree is built at, chosen at configure time. A measurement knob rather than a feature: the
// default is the width measured fastest, and another one may change which of two equally near surfaces wins a tie.
inline constexpr std::size_t bvh_width = PT_BVH_WIDTH;
static_assert(BvhWidth<bvh_width>, "PT_BVH_WIDTH must be 2, 4 or 8");

// One slot of a wide node: nothing, another node, or a leaf. Eight bytes, a leaf's
// own: a count of zero marks a node, and a node index no array can reach marks nothing.
// Trivial, like the leaf it wraps: a stack of them is declared for free, and an empty
// slot is one that empty() made.
class BvhChild {
public:
    // Uninitialized, like an int: every reference is made by one of the factories below.
    BvhChild() noexcept = default;

    [[nodiscard]] static constexpr BvhChild empty() noexcept {
        return BvhChild(BvhLeaf{.offset = no_node, .count = 0, .kind = PrimitiveKind{}});
    }

    [[nodiscard]] static constexpr BvhChild from_node(std::uint32_t node) noexcept {
        assert(node != no_node);
        return BvhChild(BvhLeaf{.offset = node, .count = 0, .kind = PrimitiveKind{}});
    }

    [[nodiscard]] static constexpr BvhChild from_leaf(BvhLeaf leaf) noexcept {
        assert(leaf.count > 0);
        return BvhChild(leaf);
    }

    [[nodiscard]] constexpr bool is_leaf() const noexcept { return ref_.count > 0; }
    [[nodiscard]] constexpr bool is_node() const noexcept { return ref_.count == 0 && ref_.offset != no_node; }
    [[nodiscard]] constexpr bool is_empty() const noexcept { return ref_.count == 0 && ref_.offset == no_node; }

    [[nodiscard]] constexpr std::uint32_t node() const noexcept {
        assert(is_node());
        return ref_.offset;
    }

    [[nodiscard]] constexpr BvhLeaf leaf() const noexcept {
        assert(is_leaf());
        return ref_;
    }

    friend constexpr bool operator==(const BvhChild&, const BvhChild&) noexcept = default;

private:
    // The offset of an empty slot: no node array is ever that long
    static constexpr std::uint32_t no_node = std::numeric_limits<std::uint32_t>::max();
    BvhLeaf ref_; // A leaf when count > 0; otherwise offset is a node index, or no_node

    // How every factory makes a reference: whole, in one step, so no field is left unwritten.
    constexpr explicit BvhChild(BvhLeaf ref) noexcept : ref_(ref) {}
};

static_assert(sizeof(BvhChild) == 8);
static_assert(std::is_trivial_v<BvhChild>);

namespace detail {

// The bytes a node's slots take, before alignment rounds its size up.
template <std::size_t Width>
inline constexpr std::size_t wide_node_slot_bytes = Width * (6 * sizeof(Float) + sizeof(BvhChild));

// n rounded up to a whole number of a.
[[nodiscard]] constexpr std::size_t round_up(std::size_t n, std::size_t a) noexcept { return (n + a - 1) / a * a; }

// Every entry of all three axes set to value: the bounds of a node whose slots are all empty.
template <std::size_t Width>
[[nodiscard]] constexpr std::array<std::array<Float, Width>, 3> filled_slabs(Float value) noexcept {
    std::array<Float, Width> row{};
    row.fill(value);
    return {row, row, row};
}

// Every slot of a node empty: what a node holds until the collapse fills it.
template <std::size_t Width>
[[nodiscard]] constexpr std::array<BvhChild, Width> empty_children() noexcept {
    std::array<BvhChild, Width> children; // NOLINT(cppcoreguidelines-pro-type-member-init): filled below
    children.fill(BvhChild::empty());
    return children;
}

// A child waiting its turn, with the distance at which the ray enters its box.
struct WideTraversalEntry {
    BvhChild child;
    Float t_enter;
};

static_assert(std::is_trivially_default_constructible_v<WideTraversalEntry>);

} // namespace detail

// What every node starts on. A 128-byte node left where the allocator puts it - for a large array, 16 bytes into a
// line - spans three lines, and every visit pays for the third.
inline constexpr std::size_t wide_node_alignment = constructive_interference_size;

// One node of a wide BVH: up to Width children, each a box and a reference. Bounds are stored per axis and per
// side, one entry per child, so one vector load reads the same bound of every child. Leaves live in their parent's
// slots and have no node of their own. Valid slots come first; the rest hold the empty box, which the slab test of a
// finite ray never accepts - (+inf - o) and (-inf - o) are infinite, never the 0 that turns 0 * inf into NaN. A
// traversal may therefore test every slot without reading its reference, but must check that a slot it enters holds
// something: a non-finite ray is let into empty ones. Aligned so a node spans as few cache lines as its size allows;
// a std::vector of them is aligned with it.
template <std::size_t Width>
    requires BvhWidth<Width>
struct alignas(wide_node_alignment) WideBvhNode {
    std::array<std::array<Float, Width>, 3> lower = detail::filled_slabs<Width>(+infinity);
    std::array<std::array<Float, Width>, 3> upper = detail::filled_slabs<Width>(-infinity);
    std::array<BvhChild, Width> children = detail::empty_children<Width>();

    // One slot's box. Assigned interval by interval: Aabb's interval constructor
    // pads, and a stored box is already padded, so padding it again would move it.
    [[nodiscard]] constexpr Aabb child_bounds(std::size_t slot) const noexcept {
        assert(slot < Width);
        Aabb box;
        box.x = Interval(lower[0][slot], upper[0][slot]);
        box.y = Interval(lower[1][slot], upper[1][slot]);
        box.z = Interval(lower[2][slot], upper[2][slot]);
        return box;
    }

    // Fills one slot, in order: slot k is written only after slot k - 1.
    constexpr void set_child(std::size_t slot, const Aabb& bounds, BvhChild child) noexcept {
        assert(slot < Width);
        assert(slot == 0 || !children[slot - 1].is_empty());

        for (std::size_t axis = 0; axis < 3; ++axis) {
            lower[axis][slot] = bounds.axis_interval(static_cast<int>(axis)).min;
            upper[axis][slot] = bounds.axis_interval(static_cast<int>(axis)).max;
        }
        children[slot] = child;
    }

    // Slots in use: the valid ones are packed first.
    [[nodiscard]] constexpr std::size_t child_count() const noexcept {
        return static_cast<std::size_t>(std::ranges::find(children, true, &BvhChild::is_empty) - children.begin());
    }
};

// A node is its slots, rounded up to whole alignment units. In float every width fills its lines exactly, so nothing
// is padded; a double node pads to the next line. Trivially copyable either way: it is copied to a device as it is.
static_assert(sizeof(WideBvhNode<2>) == detail::round_up(detail::wide_node_slot_bytes<2>, wide_node_alignment));
static_assert(sizeof(WideBvhNode<4>) == detail::round_up(detail::wide_node_slot_bytes<4>, wide_node_alignment));
static_assert(sizeof(WideBvhNode<8>) == detail::round_up(detail::wide_node_slot_bytes<8>, wide_node_alignment));
static_assert(!std::is_same_v<Float, float> || sizeof(WideBvhNode<4>) == detail::wide_node_slot_bytes<4>);
static_assert(std::is_trivially_copyable_v<WideBvhNode<4>>);

// A wide tree without its primitives, as a collapse leaves it. The same
// questions as BvhTopology, answered for a format that keeps leaves in their parents.
template <std::size_t Width>
    requires BvhWidth<Width>
struct WideBvhTopology {
    std::vector<WideBvhNode<Width>> nodes; // Depth first; nodes[0] is the root whenever the root is a node
    BvhChild root = BvhChild::empty();     // Empty, the tree's only leaf, or node 0
    Aabb bounds;                           // Root box; the empty box when the tree is empty
    std::size_t leaf_count{};
    int max_depth{};  // Deepest node, the root at 0; leaves live in their parents and add no depth
    Float sah_cost{}; // The binary build's figure: the cost model the tree was shaped by

    // Whether the tree holds no primitive. Asked here rather than read off `nodes`: a format that keeps its
    // leaves in their parents holds no node at all for a tree that is one leaf.
    [[nodiscard]] bool empty() const noexcept { return root.is_empty(); }

    // Root bounds, or an empty box when the tree is empty.
    [[nodiscard]] Aabb bounding_box() const noexcept { return bounds; }

    // The run the whole tree is when it is a single leaf; nothing otherwise, an empty tree included.
    [[nodiscard]] std::optional<BvhLeaf> root_leaf() const noexcept {
        if (!root.is_leaf()) return std::nullopt;
        return root.leaf();
    }
};

// The tree every scene query walks: a wide tree at the engine's width.
using WideTopology = WideBvhTopology<bvh_width>;

/// Rebuilds a binary tree as a wide one, without changing a leaf. Each wide node starts from a binary interior
/// node's two children and opens, one at a time, the interior child with the largest surface area - the one a ray
/// entering the node is likeliest to visit - until it is full or holds only leaves. An opened child is replaced in
/// place by its two children, so the leaves keep the binary tree's depth-first order. Instantiated for every width
/// BvhWidth allows.
template <std::size_t Width>
    requires BvhWidth<Width>
[[nodiscard]] WideBvhTopology<Width> collapse_bvh(const BvhTopology& binary);

// A leaf test: handed the run a leaf names and the interval still open, it reports the nearest hit it found
// inside that interval, or nothing. What a hit records is the test's own business; traversal only narrows by t.
template <typename F>
concept BvhLeafTest = std::invocable<F&, const BvhLeaf&, const Interval&> &&
                      std::same_as<std::invoke_result_t<F&, const BvhLeaf&, const Interval&>, std::optional<Float>>;

// A node test: built once per query from the ray's origin and reciprocal direction, then asked at every node entered,
// so an implementation can prepare the ray once. Bit k of the answer is set when slot k's box is hit, and t_enter[k]
// then holds the distance the ray enters it at; entries of slots missed are unspecified. Every implementation agrees
// with Aabb::intersect on every slot, to the bit, NaN cases included. Empty slots are tested like the rest: a finite
// ray rejects their empty box, a non-finite one may not. The one step of the traversal an instruction set may
// replace; the order of visits, the stack and the empty-slot check stay shared.
template <typename T, std::size_t Width>
concept BvhChildTest = std::constructible_from<T, const Point3&, const Vec3&> &&
                       requires(const T& test, const WideBvhNode<Width>& node, const Interval& ray_t, std::array<Float, Width>& t_enter) {
                           { test(node, ray_t, t_enter) } noexcept -> std::same_as<std::uint32_t>;
                       };

// The reference every other node test is held to: each slot asks Aabb::intersect itself.
template <std::size_t Width>
    requires BvhWidth<Width>
class ScalarChildTest {
public:
    ScalarChildTest(const Point3& origin, const Vec3& inv_dir) noexcept : origin_(origin), inv_dir_(inv_dir) {}

    [[nodiscard]] std::uint32_t operator()(const WideBvhNode<Width>& node, const Interval& ray_t, std::array<Float, Width>& t_enter) const noexcept {
        std::uint32_t hits = 0;
        for (std::size_t slot = 0; slot < Width; ++slot) {
            const std::optional<Float> t = node.child_bounds(slot).intersect(origin_, inv_dir_, ray_t);
            if (t) {
                t_enter[slot] = *t;
                hits |= std::uint32_t{1} << slot;
            }
        }
        return hits;
    }

private:
    // By value: a node test never depends on the lifetime of what it was built from.
    Point3 origin_;
    Vec3 inv_dir_;
};

// Iterative, distance-ordered traversal of a wide tree. Every slot of a node is tested in one step; the nearest child
// hit is entered directly and the rest are deferred with their entry distances, nearest on top, so a hit found first
// can reject them later with a single comparison. Leaves are entered like nodes but read no node: they live in their
// parent's slots. At width 2 it asks the same boxes and the same leaves in the same order as the binary traversal.
// The node test is named by a tag rather than passed: it is built here, where the reciprocal it needs is computed.
template <std::size_t Width, BvhLeafTest LeafTest, BvhChildTest<Width> ChildTest = ScalarChildTest<Width>>
[[nodiscard]] std::optional<Float> bvh_closest_hit(const WideBvhTopology<Width>& topology, const Ray& r, const Interval& ray_t,
                                                   LeafTest leaf_test, std::type_identity<ChildTest> = {}) {
    // The node test widens its bounds for distances ahead of the origin only: a query that reached
    // behind it could lose a box there.
    assert(ray_t.min >= 0);
    if (topology.empty()) return std::nullopt;

    // Divided once per query, not once per node. It must live here rather than in Ray: a bottom-level tree is
    // walked with the ray moved into its instance's space, which has a direction of its own.
    const Vec3 inv_dir(1.0_f / r.direction().x(), 1.0_f / r.direction().y(), 1.0_f / r.direction().z());
    Float closest{ray_t.max}; // Narrowing upper bound
    bool is_hit{false};

    // Tested outside the loop to establish the invariant the body relies on: `current` always names a
    // child whose box has already been tested and passed.
    count_node_test();
    if (!topology.bounds.intersect(r.origin(), inv_dir, Interval(ray_t.min, closest))) return std::nullopt;

    // After the root's box, so a ray that misses the tree does not pay for the preparation.
    const ChildTest child_test(r.origin(), inv_dir);

    // (Width - 1) deferred children per level at most, and no tree is deeper than bvh_max_depth.
    // Left uninitialized on purpose - its entries are trivial - so a query does not pay for clearing it.
    std::array<detail::WideTraversalEntry, (Width - 1) * bvh_max_depth> stack; // NOLINT(cppcoreguidelines-pro-type-member-init)
    std::size_t stack_size{};
    BvhChild current = topology.root;

    while (true) {
        // A leaf or a node. Anything else is an empty slot, entered only by a ray whose origin or direction is not
        // finite - its slab distances are NaN on every axis, which the conservative box test keeps - and it holds
        // nothing, so it goes straight to the pop step. Checked here, once per node entered, rather than on the ray
        // once per query: that cost scenes whose tree is a single leaf several percent.
        if (current.is_leaf()) {
            // The whole leaf is the test's to consume; then fall through to the pop step.
            if (const std::optional<Float> t = leaf_test(current.leaf(), Interval(ray_t.min, closest))) {
                is_hit = true;
                closest = *t;
            }
        } else if (current.is_node()) { // interior branch
            count_node_visit();
            const WideBvhNode<Width>& node = topology.nodes[current.node()];
            count_node_tests(Width); // Every slot is tested, empty ones included: that is the work this step does

            std::array<Float, Width> t_enter; // NOLINT(cppcoreguidelines-pro-type-member-init): only slots hit are read
            const std::uint32_t hits = child_test(node, Interval(ray_t.min, closest), t_enter);
            if (hits != 0) {
                std::array<std::uint32_t, Width> order; // NOLINT(cppcoreguidelines-pro-type-member-init): only the first count are read
                std::size_t count = 0;
                for (std::uint32_t bits = hits; bits != 0; bits &= bits - 1) {
                    order[count++] = static_cast<std::uint32_t>(std::countr_zero(bits));
                }

                // Insertion sort over at most Width entries, starting from slot order: stable, so equal distances keep
                // slot order and ties go to the earlier slot, as they go left in a binary tree. std::stable_sort may
                // allocate; this cannot.
                for (std::size_t i = 1; i < count; ++i) {
                    const std::uint32_t key = order[i];
                    std::size_t j = i;
                    while (j > 0 && t_enter[order[j - 1]] > t_enter[key]) {
                        order[j] = order[j - 1];
                        --j;
                    }
                    order[j] = key;
                }

                // Farthest first, so the nearest of the deferred children is on top.
                for (std::size_t k = count; k-- > 1;) {
                    assert(stack_size < stack.size());
                    stack[stack_size++] = {.child = node.children[order[k]], .t_enter = t_enter[order[k]]};
                }
                current = node.children[order[0]];
                continue;
            }
        }

        // Pops until an entry survives the narrowed bound. More than one can have gone stale, since every
        // hit since they were pushed lowered `closest`.
        bool found{false};
        while (stack_size > 0) {
            const detail::WideTraversalEntry entry = stack[--stack_size];
            if (entry.t_enter <= closest) {
                current = entry.child;
                found = true;
                break;
            }
        }

        if (!found) return is_hit ? std::optional<Float>(closest) : std::nullopt;
    }
}

} // namespace pt
