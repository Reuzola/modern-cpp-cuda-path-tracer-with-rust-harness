#include "pt/geometry/mesh.hpp"
#include "pt/geometry/quad.hpp"
#include "pt/geometry/scene_graph.hpp"
#include "pt/geometry/sphere.hpp"
#include "pt/geometry/top_level_bvh.hpp"
#include "pt/materials/material_ref.hpp"
#include "pt/math/constants.hpp"
#include "pt/math/interval.hpp"
#include "pt/math/ray.hpp"
#include "pt/math/sampler.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/transform.hpp"
#include "pt/math/vec3.hpp"
#include "pt/scene/scene.hpp"
#include "pt/util/isa.hpp"
#include <array>
#include <bit>
#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace {

using pt::Float;
using pt::infinity;
using pt::Interval;
using pt::Isa;
using pt::MaterialRef;
using pt::Point3;
using pt::Ray;
using pt::Sampler;
using pt::Scene;
using pt::SurfaceHit;
using pt::TopLevelBvh;
using pt::Transform;
using pt::Vec3;
using pt::operator""_f;

// A rippled sheet over [-1, 1] squared: enough triangles for a tree several levels deep.
[[nodiscard]] pt::MeshData rippled_sheet() {
    constexpr std::uint32_t side = 24;
    pt::MeshData data;
    for (std::uint32_t row = 0; row <= side; ++row) {
        for (std::uint32_t column = 0; column <= side; ++column) {
            const Float x = 2.0_f * static_cast<Float>(column) / static_cast<Float>(side) - 1.0_f;
            const Float z = 2.0_f * static_cast<Float>(row) / static_cast<Float>(side) - 1.0_f;
            data.positions.emplace_back(x, 0.2_f * std::sin(5.0_f * x) * std::cos(4.0_f * z), z);
        }
    }
    for (std::uint32_t row = 0; row < side; ++row) {
        for (std::uint32_t column = 0; column < side; ++column) {
            const std::uint32_t corner = row * (side + 1) + column;
            const std::uint32_t below = corner + side + 1;
            data.indices.insert(data.indices.end(), {corner, corner + 1, below, corner + 1, below + 1, below});
        }
    }
    return data;
}

// Every kind of leaf on both levels: spheres, one of them moving, quads and triangles directly in the world,
// and all three again behind transforms that rotate and stretch. Nothing here is shaded, so no material exists.
[[nodiscard]] Scene make_scene(Isa isa) {
    Scene scene;
    const MaterialRef none{};

    Sampler sampler(11);
    for (int i = 0; i < 60; ++i) {
        const Point3 center(sampler.next_scalar(-5, 5), sampler.next_scalar(-5, 5), sampler.next_scalar(-5, 5));
        scene.add_object(scene.create_object<pt::Sphere>(center, sampler.next_scalar(0.1_f, 0.6_f), none));
    }
    scene.add_object(scene.create_object<pt::Sphere>(Point3(0, 2, 0), Point3(1, 2, 0), 0.5_f, none));
    scene.add_object(scene.create_object<pt::Quad>(Point3(-5, -5, -5), Vec3(10, 0, 0), Vec3(0, 0, 10), none));

    const pt::Mesh* const sheet = scene.create_mesh(rippled_sheet(), none);
    scene.add_object(sheet);

    const pt::GroupNode* const prop = scene.graph().add_group({
        sheet,
        scene.create_object<pt::Sphere>(Point3(0, 0.5_f, 0), 0.4_f, none),
        scene.create_object<pt::Quad>(Point3(-1, 0.3_f, -1), Vec3(2, 0, 0), Vec3(0, 0.5_f, 2), none),
    });
    for (int i = 0; i < 12; ++i) {
        const Transform placement =
            Transform::translation(Vec3(sampler.next_scalar(-4, 4), sampler.next_scalar(-4, 4), sampler.next_scalar(-4, 4))) *
            Transform::rotation_y(sampler.next_scalar(0, 360)) * Transform::rotation_x(sampler.next_scalar(0, 360)) *
            Transform::scaling(Vec3(1, sampler.next_scalar(0.5_f, 2), 1));
        scene.add_object(scene.graph().add_transform(placement, prop));
    }

    scene.build_bvh({}, isa);
    return scene;
}

struct Query {
    Ray ray;
    Interval ray_t;
};

[[nodiscard]] std::vector<Query> make_queries() {
    std::vector<Query> queries;
    const Interval ahead(0.0_f, infinity);

    Sampler sampler(12);
    for (int i = 0; i < 20'000; ++i) {
        const Point3 origin(sampler.next_scalar(-6, 6), sampler.next_scalar(-6, 6), sampler.next_scalar(-6, 6));
        std::array<Float, 3> d{sampler.next_scalar(-1, 1), sampler.next_scalar(-1, 1), sampler.next_scalar(-1, 1)};

        // A third of the rays lose one axis and some of those a second: a zero component makes the reciprocal
        // infinite, where the slab test's answer hangs on how each instruction set orders a NaN.
        if (i % 3 == 0) d[static_cast<std::size_t>(i / 3 % 3)] = 0.0_f;
        if (i % 9 == 0) d[static_cast<std::size_t>((i / 9 + 1) % 3)] = -0.0_f;

        // Every other query ends early, as a shadow ray's would.
        const Interval ray_t = (i % 2 == 0) ? ahead : Interval(0.0_f, sampler.next_scalar(0.5_f, 8));
        queries.push_back({Ray(origin, Vec3(d[0], d[1], d[2]), sampler.next_scalar()), ray_t});
    }

    // Rays no camera sends but a bad scatter could.
    constexpr Float nan = std::numeric_limits<Float>::quiet_NaN();
    queries.push_back({Ray(Point3(0, 0, 0), Vec3(0, 0, 0), 0), ahead});
    queries.push_back({Ray(Point3(0, 0, 0), Vec3(nan, 1, 0), 0), ahead});
    queries.push_back({Ray(Point3(nan, 0, 0), Vec3(0, 1, 0), 0), ahead});
    return queries;
}

// Bits, not values: `==` would accept a zero of the other sign and reject a NaN that did reproduce.
[[nodiscard]] std::array<std::byte, sizeof(Float)> bits(Float value) {
    return std::bit_cast<std::array<std::byte, sizeof(Float)>>(value);
}

[[nodiscard]] bool same_bits(const SurfaceHit& a, const SurfaceHit& b) {
    return bits(a.primitive.t) == bits(b.primitive.t) && bits(a.primitive.u) == bits(b.primitive.u) &&
           bits(a.primitive.v) == bits(b.primitive.v) && a.primitive.slot == b.primitive.slot &&
           a.primitive.kind == b.primitive.kind && a.instance == b.instance;
}

} // namespace

TEST_CASE("a world walks with the kernels it was built for", "[geometry][isa]") {
    REQUIRE(TopLevelBvh().isa() == Isa::baseline);

    for (const Isa isa : pt::all_isas) {
        if (!pt::cpu_supports(isa)) continue;
        REQUIRE(make_scene(isa).world().isa() == isa);
    }
}

TEST_CASE("every instruction set answers a query with the same bits", "[geometry][isa]") {
    if (pt::best_isa() == Isa::baseline) SKIP("this CPU runs the baseline kernels only");

    const Scene reference = make_scene(Isa::baseline);
    const std::vector<Query> queries = make_queries();

    for (const Isa isa : pt::all_isas) {
        if (isa == Isa::baseline || !pt::cpu_supports(isa)) continue;
        CAPTURE(pt::isa_name(isa));

        const Scene scene = make_scene(isa);
        int direct_hits = 0;
        int instance_hits = 0;
        int misses = 0;

        for (std::size_t i = 0; i < queries.size(); ++i) {
            const auto& [ray, ray_t] = queries[i];

            // Both start from the same report, so a miss that wrote anything shows up as a difference.
            SurfaceHit expected;
            SurfaceHit actual;
            const bool expected_hit = reference.world().intersect(ray, ray_t, expected);
            const bool actual_hit = scene.world().intersect(ray, ray_t, actual);

            CAPTURE(i);
            REQUIRE(actual_hit == expected_hit);
            REQUIRE(same_bits(actual, expected));

            if (!expected_hit)
                ++misses;
            else if (expected.instance == SurfaceHit::no_instance)
                ++direct_hits;
            else
                ++instance_hits;
        }

        // The comparison is worth what it covered: each outcome has to be common.
        REQUIRE(direct_hits > 1'000);
        REQUIRE(instance_hits > 1'000);
        REQUIRE(misses > 1'000);
    }
}
