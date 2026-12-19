#include "pt/geometry/bvh.hpp"
#include "pt/geometry/bvh_leaf.hpp"
#include "pt/geometry/bvh_node.hpp"
#include "pt/geometry/primitive_kind.hpp"
#include "pt/geometry/wide_bvh.hpp"
#include "pt/math/aabb.hpp"
#include "pt/math/sampler.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include <algorithm>
#include <array>
#include <catch2/catch_message.hpp>
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <type_traits>
#include <vector>

namespace {

using pt::Aabb;
using pt::BvhBuildSettings;
using pt::BvhChild;
using pt::BvhLeaf;
using pt::Float;
using pt::Point3;
using pt::PrimitiveKind;
using pt::Sampler;
using pt::operator""_f;

// The widths a tree is built for, as types: Catch2 parametrizes a test case over types, not values.
using Width2 = std::integral_constant<std::size_t, 2>;
using Width4 = std::integral_constant<std::size_t, 4>;
using Width8 = std::integral_constant<std::size_t, 8>;

// Random boxes, some flat on an axis so Aabb's padding is part of what the collapse carries over.
[[nodiscard]] std::vector<Aabb> random_boxes(int count, std::uint64_t seed) {
    Sampler sampler{pt::sampler_seed(seed, 0, 0)};

    std::vector<Aabb> boxes;
    boxes.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        // Drawn through Vec3::random, which sequences its draws: the order arguments are evaluated in is unspecified.
        const Point3 corner = pt::Vec3::random(-10.0_f, 10.0_f, sampler);
        boxes.emplace_back(corner, corner + pt::Vec3::random(0.0_f, 2.0_f, sampler));
    }
    return boxes;
}

// Kinds drawn independently of the boxes, so the build meets ranges of mixed kinds at every depth.
[[nodiscard]] std::vector<PrimitiveKind> random_kinds(std::size_t count, std::uint64_t seed) {
    constexpr std::array all{PrimitiveKind::sphere, PrimitiveKind::quad, PrimitiveKind::triangle, PrimitiveKind::instance};
    Sampler sampler{pt::sampler_seed(seed, 1, 0)};

    std::vector<PrimitiveKind> kinds;
    kinds.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
        kinds.push_back(all[sampler.next_below(static_cast<std::uint32_t>(all.size()))]);
    return kinds;
}

// Exact: a slot's box is copied and unioned, never computed, so not even the last bit may differ.
[[nodiscard]] bool same_box(const Aabb& a, const Aabb& b) {
    return a.x.min == b.x.min && a.x.max == b.x.max && a.y.min == b.y.min && a.y.max == b.y.max && a.z.min == b.z.min &&
           a.z.max == b.z.max;
}

// Every leaf of the binary tree, in its depth-first order: the order the node array already holds them in.
[[nodiscard]] std::vector<BvhLeaf> binary_leaves(const pt::BvhTopology& binary) {
    std::vector<BvhLeaf> leaves;
    for (const pt::BvhNode& node : binary.nodes) {
        if (node.is_leaf()) leaves.push_back(node.leaf());
    }
    return leaves;
}

// What a walk of the wide tree saw, for the claims made over the whole tree at once.
struct WideWalk {
    std::vector<BvhLeaf> leaves; // Depth first, slot by slot
    std::size_t nodes{};
    int max_depth{};
};

// Walks the node at `index`, checking every node on the way, and returns the union of the primitive bounds it covers.
// A slot's box must be exactly that union over its own subtree: union is min and max, which round nothing.
template <std::size_t Width>
Aabb check_node(const pt::WideBvhTopology<Width>& tree, std::span<const Aabb> ordered, std::uint32_t index, int depth, WideWalk& walk) {
    REQUIRE(index < tree.nodes.size());
    const pt::WideBvhNode<Width>& node = tree.nodes[index];
    ++walk.nodes;
    walk.max_depth = std::max(walk.max_depth, depth);

    // A wide node stands for a binary interior node, so it has two children at least; and they are packed.
    const std::size_t children = node.child_count();
    REQUIRE(children >= 2);
    REQUIRE(children <= Width);

    Aabb covered;
    bool all_leaves = true;
    for (std::size_t slot = 0; slot < children; ++slot) {
        const BvhChild child = node.children[slot];
        Aabb expected;
        if (child.is_leaf()) {
            const BvhLeaf leaf = child.leaf();
            walk.leaves.push_back(leaf);
            for (std::size_t k = leaf.offset; k < leaf.offset + leaf.count; ++k)
                expected = Aabb(expected, ordered[k]);
        } else {
            all_leaves = false;
            // Depth first: a child is laid out after its parent.
            REQUIRE(child.node() > index);
            expected = check_node(tree, ordered, child.node(), depth + 1, walk);
        }
        INFO("node " << index << " slot " << slot);
        REQUIRE(same_box(node.child_bounds(slot), expected));
        covered = Aabb(covered, expected);
    }

    // Greedy collapse stops short of the width only when nothing is left to open.
    if (children < Width) REQUIRE(all_leaves);

    // An empty slot is the empty box with an empty reference, which no slab test can accept.
    for (std::size_t slot = children; slot < Width; ++slot) {
        REQUIRE(node.children[slot].is_empty());
        REQUIRE(same_box(node.child_bounds(slot), Aabb()));
    }
    return covered;
}

// A binary tree written out by hand, so the test knows which child the collapse must open first:
//
//         root
//        /    \
//       L      R            L is small, R is large
//      / \    / \
//     a   b  R1  e          R1 is larger than both L and e
//           /  \
//          c    d
//
// Depth first: 0 root, 1 L, 2 a, 3 b, 4 R, 5 R1, 6 c, 7 d, 8 e. Leaves a..e hold slots 0..4, one each.
[[nodiscard]] pt::BvhTopology hand_built_tree() {
    const auto box = [](Float x0, Float y0, Float z0, Float x1, Float y1, Float z1) {
        return Aabb(Point3(x0, y0, z0), Point3(x1, y1, z1));
    };
    const auto leaf = [](const Aabb& b, std::uint32_t slot) {
        return pt::BvhNode{.bbox = b, .offset = slot, .count = 1, .kind = PrimitiveKind::sphere};
    };
    const auto interior = [](const Aabb& b, std::uint32_t right) { return pt::BvhNode{.bbox = b, .offset = right}; };

    const Aabb a = box(0, 0, 0, 1, 1, 1);
    const Aabb b = box(1, 0, 0, 2, 1, 1);
    const Aabb c = box(10, 10, 10, 20, 20, 20);
    const Aabb d = box(20, 10, 10, 30, 20, 20);
    const Aabb e = box(10, 20, 10, 30, 21, 20);
    const Aabb l(a, b);
    const Aabb r1(c, d);
    const Aabb r(r1, e);

    pt::BvhTopology tree;
    tree.nodes = {interior(Aabb(l, r), 4), interior(l, 3), leaf(a, 0), leaf(b, 1), interior(r, 8),
                  interior(r1, 7), leaf(c, 2), leaf(d, 3), leaf(e, 4)};
    tree.leaf_count = 5;
    tree.max_depth = 3;
    tree.sah_cost = 2.5_f;
    return tree;
}

[[nodiscard]] BvhLeaf slot_leaf(std::uint32_t slot) { return BvhLeaf{.offset = slot, .count = 1, .kind = PrimitiveKind::sphere}; }

} // namespace

TEST_CASE("a child reference is exactly one of empty, a node or a leaf", "[geometry][wide_bvh]") {
    const BvhChild empty = BvhChild::empty();
    const BvhChild node = BvhChild::from_node(0);
    const BvhChild leaf = BvhChild::from_leaf(BvhLeaf{.offset = 7, .count = 3, .kind = PrimitiveKind::quad});

    REQUIRE(empty.is_empty());
    REQUIRE_FALSE(empty.is_node());
    REQUIRE_FALSE(empty.is_leaf());

    REQUIRE(node.is_node());
    REQUIRE_FALSE(node.is_empty());
    REQUIRE_FALSE(node.is_leaf());
    REQUIRE(node.node() == 0);

    REQUIRE(leaf.is_leaf());
    REQUIRE_FALSE(leaf.is_empty());
    REQUIRE_FALSE(leaf.is_node());
    REQUIRE(leaf.leaf() == BvhLeaf{.offset = 7, .count = 3, .kind = PrimitiveKind::quad});
}

TEMPLATE_TEST_CASE("a default node is every slot empty", "[geometry][wide_bvh]", Width2, Width4, Width8) {
    constexpr std::size_t width = TestType::value;
    const pt::WideBvhNode<width> node;

    REQUIRE(node.child_count() == 0);
    for (std::size_t slot = 0; slot < width; ++slot) {
        REQUIRE(node.children[slot].is_empty());
        REQUIRE(same_box(node.child_bounds(slot), Aabb()));
    }
}

TEMPLATE_TEST_CASE("a slot hands back the box it was given, bit for bit", "[geometry][wide_bvh]", Width2, Width4, Width8) {
    constexpr std::size_t width = TestType::value;

    // Flat on y, so the box carries Aabb's padding: reading the slot back through the padding constructor would pad
    // it again and move it.
    const Aabb flat(Point3(1000.0_f, 3.0_f, -2.0_f), Point3(1003.5_f, 3.0_f, 7.25_f));
    pt::WideBvhNode<width> node;
    node.set_child(0, flat, BvhChild::from_leaf(slot_leaf(0)));

    REQUIRE(same_box(node.child_bounds(0), flat));
    REQUIRE(node.child_count() == 1);
}

TEMPLATE_TEST_CASE("an empty binary tree collapses to an empty wide one", "[geometry][wide_bvh]", Width2, Width4, Width8) {
    constexpr std::size_t width = TestType::value;
    const pt::WideBvhTopology<width> tree = pt::collapse_bvh<width>(pt::BvhTopology{});

    REQUIRE(tree.empty());
    REQUIRE(tree.nodes.empty());
    REQUIRE_FALSE(tree.root_leaf().has_value());
    REQUIRE(tree.bounding_box().x.size() < 0.0_f);
    REQUIRE(tree.leaf_count == 0);
    REQUIRE(tree.max_depth == 0);
}

TEMPLATE_TEST_CASE("a tree that is one leaf keeps it as its root and holds no node", "[geometry][wide_bvh]", Width2, Width4, Width8) {
    constexpr std::size_t width = TestType::value;
    const std::array<Aabb, 3> boxes{Aabb(Point3(0, 0, 0), Point3(1, 1, 1)), Aabb(Point3(0.5_f, 0, 0), Point3(1.5_f, 1, 1)),
                                    Aabb(Point3(0.2_f, 0.1_f, 0), Point3(1, 1, 1))};
    const pt::BvhBuildResult build = pt::build_bvh_topology(boxes, PrimitiveKind::triangle, BvhBuildSettings{.traversal_cost = 100.0_f});
    REQUIRE(build.topology.root_leaf().has_value());

    const pt::WideBvhTopology<width> tree = pt::collapse_bvh<width>(build.topology);

    REQUIRE_FALSE(tree.empty());
    REQUIRE(tree.nodes.empty());
    REQUIRE(tree.root_leaf() == build.topology.root_leaf());
    REQUIRE(same_box(tree.bounding_box(), build.topology.bounding_box()));
    REQUIRE(tree.leaf_count == 1);
    REQUIRE(tree.max_depth == 0);
}

TEMPLATE_TEST_CASE("a collapsed tree keeps every leaf, in order, under exact boxes", "[geometry][wide_bvh]", Width2, Width4, Width8) {
    constexpr std::size_t width = TestType::value;
    const BvhBuildSettings settings = GENERATE(BvhBuildSettings{}, BvhBuildSettings{.max_leaf_size = 1}, BvhBuildSettings{.depth_limit = 4});
    const bool mixed = GENERATE(false, true);
    CAPTURE(settings.max_leaf_size, settings.depth_limit, mixed);

    const std::vector<Aabb> boxes = random_boxes(500, 1729);
    const pt::BvhBuildResult build =
        mixed ? pt::build_bvh_topology(boxes, random_kinds(boxes.size(), 1730), settings) : pt::build_bvh_topology(boxes, PrimitiveKind::sphere, settings);
    REQUIRE_FALSE(build.topology.root_leaf().has_value());

    // Laid out in the build's order, as a tree's owner lays out its primitives: a leaf's run indexes this.
    std::vector<Aabb> ordered;
    ordered.reserve(boxes.size());
    for (const std::uint32_t index : build.primitive_order)
        ordered.push_back(boxes[index]);

    const pt::WideBvhTopology<width> tree = pt::collapse_bvh<width>(build.topology);
    REQUIRE(tree.root.is_node());
    REQUIRE(tree.root.node() == 0);

    WideWalk walk;
    const Aabb covered = check_node(tree, ordered, 0, 0, walk);

    // Nothing is dropped, duplicated, merged or reordered: depth first, slot by slot, the leaves are the binary
    // tree's own, in its own order. Order is what settles ties between equally near children.
    REQUIRE(walk.leaves == binary_leaves(build.topology));
    REQUIRE(tree.leaf_count == build.topology.leaf_count);

    // Every node is reachable from the root, and the root box is the union of everything.
    REQUIRE(walk.nodes == tree.nodes.size());
    REQUIRE(same_box(tree.bounding_box(), covered));
    REQUIRE(same_box(tree.bounding_box(), build.topology.bounding_box()));

    // The depth recorded is the depth walked, and a wide node is never deeper than the binary node it stands for:
    // the binary tree's deepest node is a leaf, which here lives in its parent.
    REQUIRE(tree.max_depth == walk.max_depth);
    REQUIRE(tree.max_depth < build.topology.max_depth);

    // Each node opens at least one binary interior node and at most width - 1 of them, so the node count lies
    // between (leaves - 1) / (width - 1) and leaves - 1; at width 2 it is exactly the binary interior count.
    const std::size_t interior = build.topology.leaf_count - 1;
    REQUIRE(tree.nodes.size() <= interior);
    REQUIRE(tree.nodes.size() * (width - 1) >= interior);
    if constexpr (width == 2) REQUIRE(tree.nodes.size() == interior);

    // The build's cost figure travels with the tree: it describes the model the tree was shaped by.
    REQUIRE(tree.sah_cost == build.topology.sah_cost);
}

TEST_CASE("a wide node opens its largest child first, in place", "[geometry][wide_bvh]") {
    const pt::BvhTopology binary = hand_built_tree();

    SECTION("width 2 keeps the binary shape, leaves folded into their parents") {
        const pt::WideBvhTopology<2> tree = pt::collapse_bvh<2>(binary);
        REQUIRE(tree.nodes.size() == 4);

        // Depth first: root, L, R, R1.
        REQUIRE(tree.nodes[0].children[0] == BvhChild::from_node(1));
        REQUIRE(tree.nodes[0].children[1] == BvhChild::from_node(2));
        REQUIRE(tree.nodes[1].children[0] == BvhChild::from_leaf(slot_leaf(0)));
        REQUIRE(tree.nodes[1].children[1] == BvhChild::from_leaf(slot_leaf(1)));
        REQUIRE(tree.nodes[2].children[0] == BvhChild::from_node(3));
        REQUIRE(tree.nodes[2].children[1] == BvhChild::from_leaf(slot_leaf(4)));
        REQUIRE(tree.nodes[3].children[0] == BvhChild::from_leaf(slot_leaf(2)));
        REQUIRE(tree.nodes[3].children[1] == BvhChild::from_leaf(slot_leaf(3)));
        REQUIRE(tree.max_depth == 2);
    }

    SECTION("width 4 opens R, then R1 rather than L, and leaves L a node of its own") {
        // [L, R] -> R is larger -> [L, R1, e] -> R1 is the largest interior child -> [L, c, d, e]. Opening the first
        // interior child instead would give [a, b, R1, e]; opening in any position but its own would reorder.
        const pt::WideBvhTopology<4> tree = pt::collapse_bvh<4>(binary);
        REQUIRE(tree.nodes.size() == 2);

        REQUIRE(tree.nodes[0].child_count() == 4);
        REQUIRE(tree.nodes[0].children[0] == BvhChild::from_node(1));
        REQUIRE(tree.nodes[0].children[1] == BvhChild::from_leaf(slot_leaf(2)));
        REQUIRE(tree.nodes[0].children[2] == BvhChild::from_leaf(slot_leaf(3)));
        REQUIRE(tree.nodes[0].children[3] == BvhChild::from_leaf(slot_leaf(4)));

        REQUIRE(tree.nodes[1].child_count() == 2);
        REQUIRE(tree.nodes[1].children[0] == BvhChild::from_leaf(slot_leaf(0)));
        REQUIRE(tree.nodes[1].children[1] == BvhChild::from_leaf(slot_leaf(1)));
        REQUIRE(tree.max_depth == 1);
    }

    SECTION("width 8 opens everything into one node, short of the width") {
        const pt::WideBvhTopology<8> tree = pt::collapse_bvh<8>(binary);
        REQUIRE(tree.nodes.size() == 1);
        REQUIRE(tree.nodes[0].child_count() == 5);
        for (std::uint32_t slot = 0; slot < 5; ++slot)
            REQUIRE(tree.nodes[0].children[slot] == BvhChild::from_leaf(slot_leaf(slot)));
        REQUIRE(tree.max_depth == 0);
    }
}
