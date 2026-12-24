#include "pt/core/hit_record.hpp"
#include "pt/core/hittable.hpp"
#include "pt/geometry/bottom_level_bvh.hpp"
#include "pt/geometry/box.hpp"
#include "pt/geometry/bvh.hpp"
#include "pt/geometry/instance.hpp"
#include "pt/geometry/level.hpp"
#include "pt/geometry/mesh.hpp"
#include "pt/geometry/primitive_kind.hpp"
#include "pt/geometry/primitive_store.hpp"
#include "pt/geometry/quad.hpp"
#include "pt/geometry/sphere.hpp"
#include "pt/geometry/top_level_bvh.hpp"
#include "pt/geometry/triangle.hpp"
#include "pt/geometry/wide_bvh.hpp"
#include "pt/materials/lambertian.hpp"
#include "pt/materials/material_ref.hpp"
#include "pt/materials/material_store.hpp"
#include "pt/math/aabb.hpp"
#include "pt/math/constants.hpp"
#include "pt/math/interval.hpp"
#include "pt/math/ray.hpp"
#include "pt/math/sampler.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/transform.hpp"
#include "pt/math/vec3.hpp"
#include "pt/textures/texture_ref.hpp"
#include "pt/util/arena.hpp"
#include "support/placed_reference.hpp"
#include "support/reference_hittables.hpp"
#include "support/test_support.hpp"
#include <algorithm>
#include <array>
#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace {

using pt::Aabb;
using pt::BottomLevelBvh;
using pt::BvhBuildSettings;
using pt::HitRecord;
using pt::Hittable;
using pt::Instance;
using pt::Interval;
using pt::LevelItem;
using pt::Mesh;
using pt::Point3;
using pt::Ray;
using pt::Sampler;
using pt::SurfaceHit;
using pt::TopLevelBvh;
using pt::Transform;
using pt::Vec3;
using pt::operator""_f;
using pt_test::Placed;
using pt_test::random_triangles;
using pt_test::ray_inside;
using pt_test::ray_into;
using pt_test::reference_hit;
using pt_test::ReferenceHit;
using pt_test::same_bits;
using pt_test::same_record;

const Interval visible{0.0_f, pt::infinity};

// A scene of both levels and every kind: world-space spheres, quads and two meshes beside five instances of two
// bottom-level trees, one mixing spheres with a mesh and one of quads only. Every object gets a material of
// its own, so a record names the object it came from. Immovable: the trees point at the objects.
class TwoLevelScene {
public:
    explicit TwoLevelScene(std::uint64_t seed) {
        Sampler sampler{pt::sampler_seed(seed, 0, 0)};

        std::vector<LevelItem> spheres_and_mesh;
        spheres_and_mesh.reserve(12 + 1);
        for (int i = 0; i < 12; ++i)
            spheres_and_mesh.emplace_back(add_sphere(sampler, bottom_contents_[0]));
        spheres_and_mesh.emplace_back(add_mesh(sampler, bottom_contents_[0]));

        std::vector<LevelItem> quads;
        quads.reserve(10);
        for (int i = 0; i < 10; ++i)
            quads.emplace_back(add_quad(sampler, bottom_contents_[1]));

        // A rotation with a non-uniform scale, a plain translation, a mirror, a tilt and a turn: every kind of
        // matrix the loader can compose, so a wrong space for the fill shows up as a wrong point or normal.
        const std::array placements{
            Transform::translation(Vec3(14, 0, 0)) * Transform::rotation_y(35.0_f) * Transform::scaling(Vec3(1.5_f, 0.7_f, 1.2_f)),
            Transform::translation(Vec3(-14, 3, 2)),
            Transform::translation(Vec3(0, 14, -3)) * Transform::scaling(Vec3(-1, 1, 1)),
            Transform::translation(Vec3(2, -14, 4)) * Transform::rotation_x(-60.0_f) * Transform::rotation_z(20.0_f),
            Transform::translation(Vec3(-3, -2, 14)) * Transform::rotation_z(75.0_f),
        };
        const std::array<std::uint32_t, 5> names{0, 1, 1, 0, 0};

        // Interleaved: world-space primitives before, between and after the instances, the way a scene
        // graph's order mixes them.
        for (int i = 0; i < 20; ++i)
            top_items_.emplace_back(add_sphere(sampler, top_placed_));
        top_items_.emplace_back(Instance(placements[0], names[0]));
        for (int i = 0; i < 20; ++i)
            top_items_.emplace_back(add_quad(sampler, top_placed_));
        top_items_.emplace_back(add_mesh(sampler, top_placed_));
        for (std::size_t k = 1; k < 5; ++k)
            top_items_.emplace_back(Instance(placements[k], names[k]));

        // A second mesh in the same level: its triangles interleave with the first one's in the leaves, so
        // only a per-slot record of the mesh gets their materials right.
        top_items_.emplace_back(add_mesh(sampler, top_placed_));

        bottom_items_[0] = std::move(spheres_and_mesh);
        bottom_items_[1] = std::move(quads);

        // The reference sees every object of a tree once per instance of it, through that instance.
        reference_ = top_placed_;
        for (std::size_t k = 0; k < 5; ++k) {
            for (const Placed& object : bottom_contents_[names[k]])
                reference_.push_back(Placed{.object = object.object, .instance = Instance(placements[k], names[k])});
        }
    }

    TwoLevelScene(const TwoLevelScene&) = delete;
    TwoLevelScene& operator=(const TwoLevelScene&) = delete;

    [[nodiscard]] TopLevelBvh build(const BvhBuildSettings& top_settings, const BvhBuildSettings& bottom_settings) const {
        std::vector<BottomLevelBvh> bottom;
        bottom.emplace_back(bottom_items_[0], bottom_settings);
        bottom.emplace_back(bottom_items_[1], bottom_settings);
        return TopLevelBvh(top_items_, std::move(bottom), top_settings);
    }

    [[nodiscard]] std::span<const Placed> reference() const noexcept { return reference_; }

    // Whether a reference index is one of the world-space objects rather than one seen through an instance.
    [[nodiscard]] bool is_top_level(std::size_t index) const noexcept { return index < top_placed_.size(); }

private:
    [[nodiscard]] pt::MaterialRef new_material() { return materials_.add(pt::Lambertian{albedo_}); }

    const pt::Sphere* add_sphere(Sampler& sampler, std::vector<Placed>& placed) {
        const Point3 centre{sampler.next_scalar(-10.0_f, 10.0_f), sampler.next_scalar(-10.0_f, 10.0_f), sampler.next_scalar(-10.0_f, 10.0_f)};
        const pt::Sphere* sphere = objects_.create<pt::Sphere>(centre, sampler.next_scalar(0.3_f, 1.5_f), new_material());
        placed.push_back(Placed{.object = sphere, .instance = std::nullopt});
        return sphere;
    }

    const pt::Quad* add_quad(Sampler& sampler, std::vector<Placed>& placed) {
        const Point3 corner{sampler.next_scalar(-10.0_f, 10.0_f), sampler.next_scalar(-10.0_f, 10.0_f), sampler.next_scalar(-10.0_f, 10.0_f)};
        const Vec3 u = Vec3::random(-3.0_f, 3.0_f, sampler);
        const Vec3 v = Vec3::random(-3.0_f, 3.0_f, sampler);
        const pt::Quad* quad = objects_.create<pt::Quad>(corner, u, v, new_material());
        placed.push_back(Placed{.object = quad, .instance = std::nullopt});
        return quad;
    }

    // The mesh as the trees see it, and each of its triangles as a standalone Triangle for the reference.
    const Mesh* add_mesh(Sampler& sampler, std::vector<Placed>& placed) {
        const pt::MaterialRef material = new_material();
        meshes_.push_back(std::make_unique<Mesh>(random_triangles(sampler, 24), material));
        const Mesh* mesh = meshes_.back().get();

        for (std::size_t i = 0; i < mesh->triangle_count(); ++i) {
            const auto [a, b, c] = mesh->triangle(i);
            placed.push_back(Placed{.object = objects_.create<pt_test::Triangle>(a, b, c, material), .instance = std::nullopt});
        }
        return mesh;
    }

    // A ref no lookup follows: geometry never shades, and reads only the uv bit.
    const pt::TextureRef albedo_{pt::TextureKind::solid_color, 0, false};
    pt::MaterialStore materials_;
    pt::Arena<Hittable> objects_;
    std::vector<std::unique_ptr<Mesh>> meshes_;

    std::vector<LevelItem> top_items_;
    std::array<std::vector<LevelItem>, 2> bottom_items_;
    std::vector<Placed> top_placed_;
    std::array<std::vector<Placed>, 2> bottom_contents_;
    std::vector<Placed> reference_;
};

// What a stream of rays found, by where the winner sat: a test that never sees both kinds of winner
// has not exercised both fills.
struct Winners {
    int top_level{};
    int instanced{};
};

void require_same_answer(const TopLevelBvh& tree, const TwoLevelScene& scene, const Ray& r, const Interval& ray_t, Winners& winners) {
    SurfaceHit found;
    const bool hit = tree.intersect(r, ray_t, found);
    const std::optional<ReferenceHit> expected = reference_hit(scene.reference(), r, ray_t);

    INFO("origin (" << r.origin().x() << ", " << r.origin().y() << ", " << r.origin().z() << ")  direction ("
                    << r.direction().x() << ", " << r.direction().y() << ", " << r.direction().z() << ")");
    REQUIRE(hit == expected.has_value());
    if (!expected) return;

    // The report alone already tells the level the winner sat on, before anything is filled.
    const bool top_level = scene.is_top_level(expected->index);
    REQUIRE((found.instance == SurfaceHit::no_instance) == top_level);

    HitRecord rec;
    tree.fill(found, r, rec);
    REQUIRE(same_record(rec, expected->rec));

    // The distance a caller clips against before filling - the integrator's media do - is the one the record gets.
    REQUIRE(same_bits(found.t(), rec.t));

    ++(top_level ? winners.top_level : winners.instanced);
}

} // namespace

TEST_CASE("a two-level tree answers exactly like a scan of every placed primitive", "[geometry][top_level_bvh]") {
    // Leaves of one, the default, and one leaf per kind wherever the cost allows: the last puts several
    // instances in one leaf, where each must be asked only for what is nearer than the one before it.
    const BvhBuildSettings top_settings = GENERATE(BvhBuildSettings{}, BvhBuildSettings{.max_leaf_size = 1},
                                                   BvhBuildSettings{.traversal_cost = 1.0e9_f, .max_leaf_size = 64});
    const TwoLevelScene scene(41);
    const TopLevelBvh tree = scene.build(top_settings, BvhBuildSettings{});

    REQUIRE(tree.instance_count() == 5);
    REQUIRE(tree.bottom_levels().size() == 2);

    const Aabb bounds = tree.bounding_box();
    Sampler sampler{pt::sampler_seed(42, 0, 0)};
    Winners winners;

    SECTION("rays aimed into the scene") {
        for (int i = 0; i < 512; ++i)
            require_same_answer(tree, scene, ray_into(sampler, bounds), visible, winners);
    }

    SECTION("rays starting inside it") {
        for (int i = 0; i < 512; ++i)
            require_same_answer(tree, scene, ray_inside(sampler, bounds), visible, winners);
    }

    SECTION("rays whose interval ends inside it") {
        for (int i = 0; i < 512; ++i)
            require_same_answer(tree, scene, ray_into(sampler, bounds), Interval(0.001_f, sampler.next_scalar(5.0_f, 60.0_f)), winners);
    }

    REQUIRE(winners.top_level > 0);
    REQUIRE(winners.instanced > 0);
}

TEST_CASE("the top level's box holds every placed primitive", "[geometry][top_level_bvh]") {
    const TwoLevelScene scene(43);
    const TopLevelBvh tree = scene.build(BvhBuildSettings{}, BvhBuildSettings{});
    const Aabb box = tree.bounding_box();

    // Containment, not equality: an instance is bounded by its tree's box carried through the transform,
    // which a rotation loosens beyond the union of the primitives' own boxes.
    for (const Placed& placed : scene.reference()) {
        const Aabb own = placed.instance ? placed.instance->transform().apply_bounds(placed.object->bounding_box())
                                         : placed.object->bounding_box();
        REQUIRE(box.x.min <= own.x.min);
        REQUIRE(box.y.min <= own.y.min);
        REQUIRE(box.z.min <= own.z.min);
        REQUIRE(box.x.max >= own.x.max);
        REQUIRE(box.y.max >= own.y.max);
        REQUIRE(box.z.max >= own.z.max);
    }
}

TEST_CASE("a miss through either level leaves the record untouched", "[geometry][top_level_bvh]") {
    const TwoLevelScene scene(44);
    const TopLevelBvh tree = scene.build(BvhBuildSettings{}, BvhBuildSettings{});

    // Far outside everything, pointing away from it.
    HitRecord rec;
    rec.t = 42.0_f;
    REQUIRE_FALSE(tree.hit(Ray(Point3(0, 0, 500), Vec3(0, 0, 1)), visible, rec));
    REQUIRE(rec.t == 42.0_f);

    // The report a query writes into follows the same contract: only a reported candidate writes it, and a miss reports none.
    SurfaceHit report{.primitive = {.t = 42.0_f}, .instance = 7};
    REQUIRE_FALSE(tree.intersect(Ray(Point3(0, 0, 500), Vec3(0, 0, 1)), visible, report));
    REQUIRE(report.t() == 42.0_f);
    REQUIRE(report.instance == 7);
}

TEST_CASE("an empty top level misses everything", "[geometry][top_level_bvh]") {
    const TopLevelBvh empty;

    HitRecord rec;
    REQUIRE_FALSE(empty.hit(Ray(Point3(0, 0, 0), Vec3(0, 0, 1)), visible, rec));
    SurfaceHit report;
    REQUIRE_FALSE(empty.intersect(Ray(Point3(0, 0, 0), Vec3(0, 0, 1)), visible, report));
    REQUIRE(empty.bounding_box().x.size() < 0.0_f);
    REQUIRE(empty.instance_count() == 0);
}

TEST_CASE("a level of one mesh builds exactly the tree its triangles build", "[geometry][top_level_bvh]") {
    Sampler sampler{pt::sampler_seed(45, 0, 0)};
    const pt::TextureRef albedo{pt::TextureKind::solid_color, 0, false};
    pt::MaterialStore store;
    const pt::MaterialRef material = store.add(pt::Lambertian{albedo});
    const Mesh mesh(random_triangles(sampler, 200), material);

    std::vector<Aabb> bounds;
    for (std::size_t i = 0; i < mesh.triangle_count(); ++i) {
        const auto [a, b, c] = mesh.triangle(i);
        bounds.push_back(pt::triangle_bounds(a, b, c));
    }
    const pt::BvhBuildResult direct = pt::build_bvh_topology(bounds, pt::PrimitiveKind::triangle);

    const std::array<LevelItem, 1> items{&mesh};
    const BottomLevelBvh level(items);

    // A mesh reaches a level as one item and is expanded there. The expansion must hand the build the same
    // bounds in the same order a build over the mesh alone sees, or a scene whose only content is a mesh
    // would get a different tree - and different counters - for nothing.
    // Compared after the same collapse, slot by slot: a mesh's triangles land in the store in leaf order, so the
    // level's rebased offsets are the build's own.
    const pt::WideTopology expected = pt::collapse_bvh<pt::bvh_width>(direct.topology);
    const pt::WideTopology& actual = level.topology();
    REQUIRE(actual.root == expected.root);
    REQUIRE(actual.nodes.size() == expected.nodes.size());
    for (std::size_t i = 0; i < actual.nodes.size(); ++i) {
        for (std::size_t slot = 0; slot < pt::bvh_width; ++slot) {
            INFO("node " << i << " slot " << slot);
            REQUIRE(actual.nodes[i].children[slot] == expected.nodes[i].children[slot]);
            const Aabb a = actual.nodes[i].child_bounds(slot);
            const Aabb e = expected.nodes[i].child_bounds(slot);
            REQUIRE(same_bits(a.x.min, e.x.min));
            REQUIRE(same_bits(a.x.max, e.x.max));
            REQUIRE(same_bits(a.y.min, e.y.min));
            REQUIRE(same_bits(a.y.max, e.y.max));
            REQUIRE(same_bits(a.z.min, e.z.min));
            REQUIRE(same_bits(a.z.max, e.z.max));
        }
    }
}

namespace {

// What crossings() must report, worked out the way it is for a tree too large to scan: closest-hit queries
// ahead of the origin, the reversed ray for what lies behind. The reference a scan is held to.
[[nodiscard]] pt::LineCrossings crossings_by_queries(const TopLevelBvh& tree, const Ray& r) {
    pt::LineCrossings expected;

    SurfaceHit first;
    if (!tree.intersect(r, visible, first)) return expected;
    expected.ahead = first.t();

    SurfaceHit behind;
    if (tree.intersect(Ray(r.origin(), -r.direction(), r.time()), visible, behind)) {
        expected.behind = true;
        return expected;
    }

    SurfaceHit second;
    if (tree.intersect(r, Interval(first.t(), pt::infinity), second)) expected.past_ahead = second.t();
    return expected;
}

// Only what both ways promise: past_ahead where nothing lies behind, and neither field where nothing lies ahead.
void require_same_crossings(const pt::LineCrossings& actual, const pt::LineCrossings& expected) {
    REQUIRE(same_bits(actual.ahead, expected.ahead));
    if (expected.ahead == pt::infinity) return;

    REQUIRE(actual.behind == expected.behind);
    if (!expected.behind) REQUIRE(same_bits(actual.past_ahead, expected.past_ahead));
}

[[nodiscard]] pt::Float symmetric(Sampler& sampler) { return 2.0_f * sampler.next_scalar() - 1.0_f; }

// A ray from anywhere within three half-extents of the box's centre, in any direction: starting inside,
// outside with the surfaces ahead, outside with them behind, and off the line all come up often.
[[nodiscard]] Ray ray_around(Sampler& sampler, const Aabb& box) {
    const auto coordinate = [&sampler](const Interval& axis) {
        const pt::Float half = 0.5_f * axis.size();
        return axis.min + half + 3.0_f * half * symmetric(sampler);
    };
    // Drawn into named values: the order function arguments are evaluated in is unspecified.
    const pt::Float x = coordinate(box.x);
    const pt::Float y = coordinate(box.y);
    const pt::Float z = coordinate(box.z);
    const pt::Float dx = symmetric(sampler);
    const pt::Float dy = symmetric(sampler);
    const pt::Float dz = symmetric(sampler);
    return Ray(Point3(x, y, z), Vec3(dx, dy, dz));
}

// A closed cube over [-1, 1] on every axis: twelve triangles on eight shared corners.
[[nodiscard]] pt::MeshData closed_cube() {
    pt::MeshData data;
    for (int i = 0; i < 8; ++i) {
        data.positions.emplace_back((i & 1) != 0 ? 1.0_f : -1.0_f, (i & 2) != 0 ? 1.0_f : -1.0_f,
                                    (i & 4) != 0 ? 1.0_f : -1.0_f);
    }
    data.indices = {0, 1, 3, 0, 3, 2, 4, 5, 7, 4, 7, 6, 0, 1, 5, 0, 5, 4,
                    2, 3, 7, 2, 7, 6, 0, 2, 6, 0, 6, 4, 1, 3, 7, 1, 7, 5};
    return data;
}

// Everything of one kind kept in one leaf, up to twelve: a traversal step priced far above any test.
const BvhBuildSettings one_leaf{.traversal_cost = 1000.0_f, .max_leaf_size = 12};

// A ray from around the cube aimed at a point on one of its edges: both triangles that share the edge report
// the crossing there, exactly equal or a unit in the last place apart.
[[nodiscard]] Ray ray_through_edge(Sampler& sampler) {
    const int edge = static_cast<int>(sampler.next_scalar() * 12.0_f);
    const pt::Float along = symmetric(sampler);
    const pt::Float first = (edge & 1) != 0 ? 1.0_f : -1.0_f;
    const pt::Float second = (edge & 2) != 0 ? 1.0_f : -1.0_f;
    const int axis = edge / 4;
    const Point3 on_edge = axis == 0 ? Point3(along, first, second) : axis == 1 ? Point3(first, along, second)
                                                                                : Point3(first, second, along);

    const pt::Float ox = symmetric(sampler);
    const pt::Float oy = symmetric(sampler);
    const pt::Float oz = symmetric(sampler);
    const Point3 origin = on_edge + 3.0_f * Vec3(ox, oy, oz);
    return Ray(origin, on_edge - origin);
}

// Holds `tree` to the queries' answer on rays around its box, and through the cube's edges when it is the cube.
// Also requires that rays starting inside and rays finding a second crossing both came up, so a generator that
// drifted would not leave the comparison vacuous.
void require_crossings_as_queried(const TopLevelBvh& tree, std::uint64_t stream, bool through_cube_edges) {
    Sampler sampler{pt::sampler_seed(stream, 0, 0)};
    int saw_behind = 0;
    int saw_past = 0;

    for (int i = 0; i < 4000; ++i) {
        const Ray r = ray_around(sampler, tree.bounding_box());
        const pt::LineCrossings expected = crossings_by_queries(tree, r);
        CAPTURE(i);
        require_same_crossings(tree.crossings(r), expected);

        saw_behind += expected.ahead != pt::infinity && expected.behind ? 1 : 0;
        saw_past += expected.past_ahead != pt::infinity ? 1 : 0;
    }
    REQUIRE(saw_behind > 0);
    REQUIRE(saw_past > 0);

    if (!through_cube_edges) return;
    for (int i = 0; i < 4000; ++i) {
        const Ray r = ray_through_edge(sampler);
        CAPTURE(i);
        require_same_crossings(tree.crossings(r), crossings_by_queries(tree, r));
    }
}

} // namespace

TEST_CASE("crossings fold in to the same answer in any order", "[geometry][top_level_bvh][crossings]") {
    // Two crossings ahead, one behind, a copy of the nearest, and two values no query accepts: a crossing
    // at the origin and one at infinity. Every one of the 5040 orders must give the same three fields.
    const std::array<pt::Float, 7> ts{3.0_f, -1.0_f, 1.0_f, 2.0_f, 1.0_f, 0.0_f, pt::infinity};
    std::array<std::size_t, 7> order{0, 1, 2, 3, 4, 5, 6};
    do {
        pt::LineCrossings c;
        for (const std::size_t i : order)
            c.add(ts[i]);
        REQUIRE(c.ahead == 1.0_f);
        REQUIRE(c.past_ahead == 2.0_f);
        REQUIRE(c.behind);
    } while (std::ranges::next_permutation(order).found);

    // Nor does the mirror accept what the query's interval refuses: -infinity, NaN and a negative zero.
    pt::LineCrossings none;
    none.add(-pt::infinity);
    none.add(std::numeric_limits<pt::Float>::quiet_NaN());
    none.add(-0.0_f);
    REQUIRE(none.ahead == pt::infinity);
    REQUIRE(none.past_ahead == pt::infinity);
    REQUIRE_FALSE(none.behind);
}

TEST_CASE("a tree that is one leaf reports the crossings its queries find", "[geometry][top_level_bvh][crossings]") {
    SECTION("a sphere") {
        const pt::Sphere sphere(Point3(0.3_f, -0.2_f, 0.1_f), 1.7_f, pt::MaterialRef{});
        const std::array<LevelItem, 1> items{&sphere};
        const TopLevelBvh tree(items, {});
        REQUIRE(tree.topology().root_leaf().has_value());
        require_crossings_as_queried(tree, 60, false);
    }

    SECTION("a box of quads") {
        pt::Arena<Hittable> arena;
        const pt::BoxFaces faces = pt::box(arena, Point3(-1.0_f, -1.5_f, -0.7_f), Point3(1.3_f, 1.0_f, 0.9_f), pt::MaterialRef{});
        const std::vector<LevelItem> items(faces.faces.begin(), faces.faces.end());
        const TopLevelBvh tree(items, {}, one_leaf);
        REQUIRE(tree.topology().root_leaf().has_value());
        require_crossings_as_queried(tree, 61, false);
    }

    SECTION("a mesh") {
        const Mesh mesh(closed_cube(), pt::MaterialRef{});
        const std::array<LevelItem, 1> items{&mesh};
        const TopLevelBvh tree(items, {}, one_leaf);
        REQUIRE(tree.topology().root_leaf().has_value());
        require_crossings_as_queried(tree, 62, true);
    }

    SECTION("a mesh placed by an instance") {
        const Mesh mesh(closed_cube(), pt::MaterialRef{});
        const std::array<LevelItem, 1> cube{&mesh};
        std::vector<BottomLevelBvh> bottoms;
        bottoms.emplace_back(cube, one_leaf);
        const std::array<LevelItem, 1> placed{Instance(Transform::rotation_y(30.0_f), 0)};
        const TopLevelBvh tree(placed, std::move(bottoms));
        REQUIRE(tree.topology().root_leaf().has_value());
        REQUIRE(tree.bottom_levels()[0].is_single_leaf());
        require_crossings_as_queried(tree, 63, false);
    }

    SECTION("a box placed by an instance") {
        pt::Arena<Hittable> arena;
        const pt::BoxFaces faces = pt::box(arena, Point3(-1.0_f, -1.5_f, -0.7_f), Point3(1.3_f, 1.0_f, 0.9_f), pt::MaterialRef{});
        const std::vector<LevelItem> quads(faces.faces.begin(), faces.faces.end());
        std::vector<BottomLevelBvh> bottoms;
        bottoms.emplace_back(quads, one_leaf);
        const std::array<LevelItem, 1> placed{Instance(Transform::rotation_y(30.0_f), 0)};
        const TopLevelBvh tree(placed, std::move(bottoms));
        REQUIRE(tree.topology().root_leaf().has_value());
        REQUIRE(tree.bottom_levels()[0].is_single_leaf());
        require_crossings_as_queried(tree, 64, false);
    }
}

TEST_CASE("a tree of several leaves answers crossings through its queries", "[geometry][top_level_bvh][crossings]") {
    const Mesh mesh(closed_cube(), pt::MaterialRef{});
    const std::array<LevelItem, 1> items{&mesh};
    const TopLevelBvh tree(items, {}, BvhBuildSettings{.max_leaf_size = 1});
    REQUIRE_FALSE(tree.topology().root_leaf().has_value());
    require_crossings_as_queried(tree, 65, true);
}
