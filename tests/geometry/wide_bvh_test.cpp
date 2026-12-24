#include "pt/geometry/box_packet.hpp"
#include "pt/geometry/bvh.hpp"
#include "pt/geometry/bvh_leaf.hpp"
#include "pt/geometry/bvh_node.hpp"
#include "pt/geometry/primitive_kind.hpp"
#include "pt/geometry/wide_bvh.hpp"
#include "pt/math/aabb.hpp"
#include "pt/math/constants.hpp"
#include "pt/math/interval.hpp"
#include "pt/math/ray.hpp"
#include "pt/math/sampler.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include "pt/util/stats.hpp"
#include "support/box_rays.hpp"
#include <algorithm>
#include <array>
#include <catch2/catch_message.hpp>
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

using pt::Aabb;
using pt::BvhBuildSettings;
using pt::BvhChild;
using pt::BvhLeaf;
using pt::Float;
using pt::Interval;
using pt::Point3;
using pt::PrimitiveKind;
using pt::Ray;
using pt::Sampler;
using pt::Vec3;
using pt::operator""_f;
using pt_test::random_boxes;
using pt_test::random_kinds;
using pt_test::same_box;

// The widths a tree is built for, as types: Catch2 parametrizes a test case over types, not values.
using Width2 = std::integral_constant<std::size_t, 2>;
using Width4 = std::integral_constant<std::size_t, 4>;
using Width8 = std::integral_constant<std::size_t, 8>;

const Interval visible{0.0_f, pt::infinity};
constexpr int ray_count = 300;

// The leaf-test contract is checked when the template is named, not discovered as a wrong answer later.
static_assert(pt::BvhLeafTest<decltype([](BvhLeaf, const Interval&) { return std::optional<Float>{}; })>);
static_assert(!pt::BvhLeafTest<decltype([](BvhLeaf, const Interval&) { return true; })>);
static_assert(!pt::BvhLeafTest<decltype([](BvhLeaf) { return std::optional<Float>{}; })>);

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

// Primitive boxes in the build's order, as a tree's owner lays out its primitives: a leaf's run indexes this.
[[nodiscard]] std::vector<Aabb> in_build_order(std::span<const Aabb> boxes, const pt::BvhBuildResult& build) {
    std::vector<Aabb> ordered;
    ordered.reserve(boxes.size());
    for (const std::uint32_t index : build.primitive_order)
        ordered.push_back(boxes[index]);
    return ordered;
}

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

    const std::vector<Aabb> ordered = in_build_order(boxes, build);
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

TEMPLATE_TEST_CASE("the child kernel answers every slot exactly as its box would", "[geometry][wide_bvh]", Width2, Width4, Width8) {
    constexpr std::size_t width = TestType::value;
    const std::vector<Aabb> boxes = random_boxes(64, 577);
    const Aabb bounds = pt_test::union_of(boxes);
    Sampler sampler{pt::sampler_seed(43, 0, 0)};

    // This is the contract any other implementation of the kernel - a vectorized one above all - has to keep: a slot's
    // bit is set exactly when Aabb::intersect accepts its box, and then its entry distance is that test's, to the bit.
    // Empty slots are tested like the others and never accepted.
    const auto require_agrees = [](const pt::WideBvhNode<width>& node, const Ray& r, const Interval& ray_t) {
        const Vec3 inv_dir = pt_test::reciprocal(r.direction());
        std::array<Float, width> t_enter{};
        const pt::ScalarBoxTest<width> box_test(r.origin(), inv_dir);
        const std::uint32_t hits = box_test(node.boxes, ray_t, t_enter);

        REQUIRE(hits < (std::uint32_t{1} << width));
        for (std::size_t slot = 0; slot < width; ++slot) {
            const std::optional<Float> expected = node.child_bounds(slot).intersect(r.origin(), inv_dir, ray_t);
            CAPTURE(slot);
            REQUIRE(((hits >> slot) & 1U) == (expected ? 1U : 0U));
            if (expected) REQUIRE(t_enter[slot] == *expected);
        }
    };

    for (int i = 0; i < ray_count; ++i) {
        // Every fill from one slot to all of them, so empty slots sit beside valid ones in every position the
        // packing allows.
        pt::WideBvhNode<width> node;
        const std::size_t filled = 1 + static_cast<std::size_t>(i) % width;
        for (std::size_t slot = 0; slot < filled; ++slot)
            node.set_child(slot, boxes[(static_cast<std::size_t>(i) * width + slot) % boxes.size()],
                           BvhChild::from_leaf(slot_leaf(static_cast<std::uint32_t>(slot))));

        require_agrees(node, pt_test::ray_into_scene(sampler, bounds), visible);
        require_agrees(node, pt_test::ray_inside_scene(sampler, bounds), visible);
        const Ray short_ray = pt_test::ray_into_scene(sampler, bounds);
        require_agrees(node, short_ray, Interval(0.001_f, sampler.next_scalar(1.0_f, 30.0_f)));
    }

    SECTION("a zero direction component with the origin on a face: the box is kept, never lost to a NaN") {
        // 0 * inf on that axis, for each face and each sign of zero. Aabb::intersect keeps the box conservatively,
        // whichever of its two distances the NaN lands in; a kernel that ordered its min and max the other way would
        // reject it in exactly one of these four.
        const Aabb unit(Point3(0, 0, 0), Point3(1, 1, 1));
        pt::WideBvhNode<width> node;
        node.set_child(0, unit, BvhChild::from_leaf(slot_leaf(0)));

        for (const Float face : {0.0_f, 1.0_f}) {
            for (const Float zero : {0.0_f, -0.0_f}) {
                CAPTURE(face, std::signbit(zero));
                const Ray grazing(Point3(face, 0.5_f, -1.0_f), Vec3(zero, 0.0_f, 1.0_f));
                std::array<Float, width> t_enter{};
                const pt::ScalarBoxTest<width> box_test(grazing.origin(), pt_test::reciprocal(grazing.direction()));
                const std::uint32_t hits = box_test(node.boxes, visible, t_enter);
                REQUIRE(hits == 1U);
                require_agrees(node, grazing, visible);
            }
        }
    }
}

TEMPLATE_TEST_CASE("wide traversal finds what a brute-force scan finds", "[geometry][wide_bvh]", Width2, Width4, Width8) {
    constexpr std::size_t width = TestType::value;
    const BvhBuildSettings settings = GENERATE(BvhBuildSettings{}, BvhBuildSettings{.max_leaf_size = 1}, BvhBuildSettings{.depth_limit = 1});
    CAPTURE(settings.max_leaf_size, settings.depth_limit);

    const std::vector<Aabb> boxes = random_boxes(300, 2718);
    const pt::BvhBuildResult build = pt::build_bvh_topology(boxes, PrimitiveKind::sphere, settings);
    const pt::WideBvhTopology<width> tree = pt::collapse_bvh<width>(build.topology);
    const std::vector<Aabb> ordered = in_build_order(boxes, build);

    const Aabb bounds = pt_test::union_of(boxes);
    Sampler sampler{pt::sampler_seed(31, 0, 0)};

    const auto require_same_nearest = [&](const Ray& r, const Interval& ray_t) {
        const Vec3 inv_dir = pt_test::reciprocal(r.direction());

        // Only reports that narrowed are kept: traversal accepts a leaf's answer only when it is nearer than
        // everything before it, so the last one kept is the nearest overall.
        std::optional<Float> nearest_seen;
        const std::optional<Float> nearest = pt::bvh_closest_hit(tree, r, ray_t, [&](BvhLeaf leaf, const Interval& open) {
            const std::optional<Float> t = pt_test::nearest_box(std::span(ordered).subspan(leaf.offset, leaf.count), r, inv_dir, open);
            if (t) nearest_seen = t;
            return t;
        });

        const std::optional<Float> scanned = pt_test::nearest_box(boxes, r, inv_dir, ray_t);

        // Exact: both paths run the same slab test on the same boxes and the same ray. The tree only decides which
        // boxes are asked, never what they answer; equal distances are the same value whichever box reported them.
        REQUIRE(nearest == scanned);
        REQUIRE(nearest_seen == scanned);
    };

    SECTION("rays aimed through the boxes") {
        for (int i = 0; i < ray_count; ++i)
            require_same_nearest(pt_test::ray_into_scene(sampler, bounds), visible);
    }

    SECTION("rays starting among the boxes") {
        for (int i = 0; i < ray_count; ++i)
            require_same_nearest(pt_test::ray_inside_scene(sampler, bounds), visible);
    }

    SECTION("rays aimed away from the boxes") {
        for (int i = 0; i < ray_count; ++i)
            require_same_nearest(pt_test::ray_away_from_scene(sampler, bounds), visible);
    }

    SECTION("rays whose interval ends among the boxes") {
        for (int i = 0; i < ray_count; ++i) {
            const Ray r = pt_test::ray_into_scene(sampler, bounds);
            require_same_nearest(r, Interval(0.001_f, sampler.next_scalar(1.0_f, 30.0_f)));
        }
    }
}

TEMPLATE_TEST_CASE("the interval a wide traversal hands its leaves only ever narrows", "[geometry][wide_bvh]", Width2, Width4, Width8) {
    constexpr std::size_t width = TestType::value;
    const std::vector<Aabb> boxes = random_boxes(300, 1618);
    const pt::BvhBuildResult build = pt::build_bvh_topology(boxes, PrimitiveKind::sphere, BvhBuildSettings{.max_leaf_size = 1});
    const pt::WideBvhTopology<width> tree = pt::collapse_bvh<width>(build.topology);
    const std::vector<Aabb> ordered = in_build_order(boxes, build);

    Sampler sampler{pt::sampler_seed(37, 0, 0)};
    const Interval ray_t{0.0_f, 50.0_f};

    for (int i = 0; i < 200; ++i) {
        const Ray r = pt_test::ray_into_scene(sampler, pt_test::union_of(boxes));
        const Vec3 inv_dir = pt_test::reciprocal(r.direction());

        std::vector<Interval> seen;
        static_cast<void>(pt::bvh_closest_hit(tree, r, ray_t, [&](BvhLeaf leaf, const Interval& open) {
            seen.push_back(open);
            return pt_test::nearest_box(std::span(ordered).subspan(leaf.offset, leaf.count), r, inv_dir, open);
        }));

        if (seen.empty()) continue;

        // The first leaf sees the caller's interval untouched, and the lower bound never moves.
        REQUIRE(seen.front().max == ray_t.max);
        for (std::size_t k = 0; k < seen.size(); ++k) {
            REQUIRE(seen[k].min == ray_t.min);
            if (k > 0) REQUIRE(seen[k].max <= seen[k - 1].max);
        }
    }
}

TEMPLATE_TEST_CASE("a wide tree with no node still answers", "[geometry][wide_bvh]", Width2, Width4, Width8) {
    constexpr std::size_t width = TestType::value;
    const Ray along_x(Point3(-5, 0.5_f, 0.5_f), Vec3(1, 0, 0));

    SECTION("an empty tree asks no leaf") {
        int calls = 0;
        const std::optional<Float> hit = pt::bvh_closest_hit(pt::WideBvhTopology<width>{}, along_x, visible, [&](BvhLeaf, const Interval&) -> std::optional<Float> {
            ++calls;
            return 0.0_f;
        });

        REQUIRE_FALSE(hit.has_value());
        REQUIRE(calls == 0);
    }

    SECTION("a tree that is one leaf asks it once, with the caller's interval, when its box is hit") {
        const std::array<Aabb, 1> one{Aabb(Point3(0, 0, 0), Point3(1, 1, 1))};
        const pt::WideBvhTopology<width> tree = pt::collapse_bvh<width>(pt::build_bvh_topology(one, PrimitiveKind::quad).topology);
        REQUIRE(tree.nodes.empty());

        std::vector<std::pair<BvhLeaf, Interval>> calls;
        const auto record = [&](BvhLeaf leaf, const Interval& open) -> std::optional<Float> {
            calls.emplace_back(leaf, open);
            return 7.0_f;
        };

        REQUIRE(pt::bvh_closest_hit(tree, along_x, Interval(0.0_f, 40.0_f), record) == 7.0_f);
        REQUIRE(calls.size() == 1);
        REQUIRE(calls[0].first == BvhLeaf{.offset = 0, .count = 1, .kind = PrimitiveKind::quad});
        REQUIRE(calls[0].second.min == 0.0_f);
        REQUIRE(calls[0].second.max == 40.0_f);

        // Pointing away, the root box turns the ray back before the leaf is asked.
        calls.clear();
        REQUIRE_FALSE(pt::bvh_closest_hit(tree, Ray(Point3(-5, 0.5_f, 0.5_f), Vec3(-1, 0, 0)), visible, record).has_value());
        REQUIRE(calls.empty());
    }
}

TEMPLATE_TEST_CASE("a ray that is not finite is answered without entering an empty slot", "[geometry][wide_bvh]", Width2, Width4, Width8) {
    constexpr std::size_t width = TestType::value;
    const pt::WideBvhTopology<width> tree = pt::collapse_bvh<width>(hand_built_tree());

    // The slots such a ray is let into: only a width above two leaves any empty in this tree, and without them the
    // rays below could not fail there, so their presence is part of what is checked.
    std::size_t empty_slots = 0;
    for (const pt::WideBvhNode<width>& node : tree.nodes)
        empty_slots += width - node.child_count();
    REQUIRE((empty_slots == 0) == (width == 2));

    // How often each of the tree's five one-slot leaves is asked. The test answers as every kernel answers such a
    // ray: a NaN distance is never inside the interval.
    std::array<int, 5> asked{};
    const auto count_asks = [&](BvhLeaf leaf, const Interval&) -> std::optional<Float> {
        ++asked.at(leaf.offset);
        return std::nullopt;
    };

    constexpr Float nan = std::numeric_limits<Float>::quiet_NaN();
    constexpr Float inf = pt::infinity;
    const Point3 origin(0.5_f, 0.5_f, -5.0_f);
    const std::array<Ray, 6> rays{
        Ray(origin, Vec3(nan, nan, nan)),     // What normalising a zero vector gives: NaN on every axis
        Ray(origin, Vec3(inf, inf, inf)),     // Every reciprocal zero, and 0 * inf on every axis
        Ray(origin, Vec3(nan, 0.0_f, 1.0_f)), // One component suffices: the ray means nothing
        Ray(origin, Vec3(0.0_f, inf, 1.0_f)),
        Ray(Point3(nan, 0.5_f, -5.0_f), Vec3(0, 0, 1)), // A non-finite origin, for each kind of bad value
        Ray(Point3(inf, inf, inf), Vec3(0, 0, 1)),      // Rejected by every valid box, let into every empty slot
    };

    for (std::size_t i = 0; i < rays.size(); ++i) {
        CAPTURE(i);
        asked.fill(0);

        // Entering an empty slot reads node no_node: a debug build stops in BvhChild::node(), a release build reads
        // far outside the node array. That the query returns at all is half of what is checked.
        REQUIRE_FALSE(pt::bvh_closest_hit(tree, rays[i], visible, count_asks).has_value());

        // The other half: a conservative walk may ask every leaf, but none of them twice.
        REQUIRE(std::ranges::all_of(asked, [](int times) { return times <= 1; }));
    }
}

TEMPLATE_TEST_CASE("a wide query counts one visit per node and every slot of it as a box test", "[geometry][wide_bvh][stats]", Width2, Width4, Width8) {
    constexpr std::size_t width = TestType::value;
    if constexpr (!pt::stats_enabled) {
        SUCCEED("the counters are compiled out of this build");
        return;
    }

    const std::vector<Aabb> boxes = random_boxes(300, 3141);
    const pt::BvhBuildResult build = pt::build_bvh_topology(boxes, PrimitiveKind::sphere, BvhBuildSettings{.max_leaf_size = 1});
    const pt::WideBvhTopology<width> tree = pt::collapse_bvh<width>(build.topology);
    const Aabb bounds = pt_test::union_of(boxes);
    Sampler sampler{pt::sampler_seed(41, 0, 0)};

    for (int i = 0; i < 200; ++i) {
        const Ray r = i % 2 == 0 ? pt_test::ray_into_scene(sampler, bounds) : pt_test::ray_away_from_scene(sampler, bounds);
        std::uint64_t leaves_entered = 0;

        // A leaf that never reports keeps the interval open, so every leaf whose box the ray meets is entered.
        pt::reset_traversal_stats();
        static_cast<void>(pt::bvh_closest_hit(tree, r, visible, [&](BvhLeaf, const Interval&) -> std::optional<Float> {
            ++leaves_entered;
            return std::nullopt;
        }));
        const pt::TraversalStats counts = pt::traversal_snapshot();

        // A step reads one node and tests every one of its slots, empty ones included: that is the work done. A leaf
        // lives in its parent's slot, so entering one reads no node. The root's box is tested once before any step;
        // a ray that misses it reads nothing.
        REQUIRE(counts.node_tests == 1 + width * counts.node_visits);
        REQUIRE(counts.node_visits <= tree.nodes.size());
        if (counts.node_visits == 0) REQUIRE(leaves_entered == 0);
    }

    pt::reset_traversal_stats();
}

TEMPLATE_TEST_CASE("a node's children are entered nearest first, ties in slot order, and a tie is never culled", "[geometry][wide_bvh]", Width4, Width8) {
    constexpr std::size_t width = TestType::value;

    // Four boxes along x, the first two over the same x range: a ray along x enters them at the same distance. At
    // widths 4 and 8 the collapse opens all four into the root, so one node decides the whole order.
    const std::array<Aabb, 4> boxes{Aabb(Point3(0, 0, 0), Point3(1, 1, 1)), Aabb(Point3(0, 0, 0.5_f), Point3(1, 1, 1.5_f)),
                                    Aabb(Point3(3, 0, 0), Point3(4, 1, 1)), Aabb(Point3(6, 0, 0), Point3(7, 1, 1))};
    const pt::BvhBuildResult build = pt::build_bvh_topology(boxes, PrimitiveKind::sphere, BvhBuildSettings{.max_leaf_size = 1});
    const pt::WideBvhTopology<width> tree = pt::collapse_bvh<width>(build.topology);
    REQUIRE(tree.nodes.size() == 1);
    REQUIRE(tree.nodes[0].child_count() == 4);
    const std::vector<Aabb> ordered = in_build_order(boxes, build);

    const Ray along_x(Point3(-5, 0.5_f, 0.75_f), Vec3(1, 0, 0));
    const Vec3 inv_dir = pt_test::reciprocal(along_x.direction());

    // The order the contract asks for, worked out from the node itself: by entry distance, equal distances in slot
    // order. The build decides which box lands in which slot; the traversal decides only the order they are asked in.
    std::vector<std::uint32_t> expected;
    for (std::uint32_t slot = 0; slot < 4; ++slot)
        expected.push_back(slot);
    const auto entry = [&](std::uint32_t slot) { return *tree.nodes[0].child_bounds(slot).intersect(along_x.origin(), inv_dir, visible); };
    std::ranges::stable_sort(expected, {}, entry);
    REQUIRE(entry(expected[0]) == entry(expected[1])); // The tie is real

    const auto slot_of = [&](BvhLeaf leaf) {
        for (std::uint32_t slot = 0; slot < 4; ++slot)
            if (tree.nodes[0].children[slot].leaf() == leaf) return slot;
        FAIL("a leaf the node does not hold");
        return std::uint32_t{};
    };

    SECTION("with nothing reported, every child is asked, nearest first") {
        std::vector<std::uint32_t> asked;
        static_cast<void>(pt::bvh_closest_hit(tree, along_x, visible, [&](BvhLeaf leaf, const Interval&) -> std::optional<Float> {
            asked.push_back(slot_of(leaf));
            return std::nullopt;
        }));
        REQUIRE(asked == expected);
    }

    SECTION("with each box reporting its entry, the tie is still asked and the farther two are culled") {
        // The first box narrows the interval to its own entry distance. Its twin enters at exactly that distance and
        // may hold a coincident surface, so it is asked; the two behind are rejected without being asked.
        std::vector<std::uint32_t> asked;
        const std::optional<Float> nearest = pt::bvh_closest_hit(tree, along_x, visible, [&](BvhLeaf leaf, const Interval& open) {
            asked.push_back(slot_of(leaf));
            return pt_test::nearest_box(std::span(ordered).subspan(leaf.offset, leaf.count), along_x, inv_dir, open);
        });
        REQUIRE(nearest == 5.0_f);
        REQUIRE(asked == std::vector<std::uint32_t>{expected[0], expected[1]});
    }
}
