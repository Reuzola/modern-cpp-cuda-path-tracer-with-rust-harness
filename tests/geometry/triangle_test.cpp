#include "pt/core/hit_record.hpp"
#include "pt/geometry/triangle.hpp"
#include "pt/materials/lambertian.hpp"
#include "pt/materials/material_ref.hpp"
#include "pt/materials/material_store.hpp"
#include "pt/math/aabb.hpp"
#include "pt/math/constants.hpp"
#include "pt/math/interval.hpp"
#include "pt/math/ray.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include "pt/textures/texture_ref.hpp"
#include "support/reference_hittables.hpp"
#include "support/test_support.hpp"
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <cmath>
#include <limits>

namespace {

using pt::Float;
using pt::HitRecord;
using pt::Interval;
using pt::Point3;
using pt::Ray;
using pt::TriangleHit;
using pt::Vec3;
using pt_test::Triangle;
using pt::operator""_f;
using Catch::Matchers::WithinAbs;
using pt_test::require_near;
using pt_test::require_vec_near;
using pt_test::tolerance;
using pt_test::widen;

// Reference triangle: the unit right triangle in the z = 0 plane, wound so that
// cross(v1 - v0, v2 - v0) points towards +z.
const Point3 v0{0.0_f, 0.0_f, 0.0_f};
const Point3 v1{1.0_f, 0.0_f, 0.0_f};
const Point3 v2{0.0_f, 1.0_f, 0.0_f};

// Material is never looked up by the intersection path, so most cases pass a
// default ref rather than building a store they do not use.
[[nodiscard]] Triangle reference_triangle() { return Triangle(v0, v1, v2, pt::MaterialRef{}); }

// A ray shot straight down at (x, y, 0) from one unit above the plane.
[[nodiscard]] Ray ray_from_above(Float x, Float y) {
    return Ray(Point3(x, y, 1.0_f), Vec3(0.0_f, 0.0_f, -1.0_f));
}

const Interval visible{0.0_f, pt::infinity};

} // namespace

TEST_CASE("an interior hit reports distance, barycentrics and position consistently", "[geometry][triangle]") {
    const Triangle tri = reference_triangle();
    HitRecord rec;

    REQUIRE(tri.hit(ray_from_above(0.25_f, 0.25_f), visible, rec));

    REQUIRE_THAT(widen(rec.t), WithinAbs(1.0, tolerance));
    REQUIRE_THAT(widen(rec.u), WithinAbs(0.25, tolerance));
    REQUIRE_THAT(widen(rec.v), WithinAbs(0.25, tolerance));
    require_vec_near(rec.p, Point3(0.25_f, 0.25_f, 0.0_f));

    // The same point, rebuilt from the barycentric weights instead of from t.
    const Point3 reconstructed = v0 + rec.u * (v1 - v0) + rec.v * (v2 - v0);
    require_vec_near(rec.p, reconstructed);
}

TEST_CASE("barycentric weights identify the triangle's vertices", "[geometry][triangle]") {
    const Triangle tri = reference_triangle();
    HitRecord rec;

    Float expected_u = 0.0_f;
    Float expected_v = 0.0_f;
    Point3 target = v0;

    SECTION("v0 carries weight (0, 0)") {
        target = v0;
        expected_u = 0.0_f;
        expected_v = 0.0_f;
    }
    SECTION("v1 carries weight (1, 0)") {
        target = v1;
        expected_u = 1.0_f;
        expected_v = 0.0_f;
    }
    SECTION("v2 carries weight (0, 1)") {
        target = v2;
        expected_u = 0.0_f;
        expected_v = 1.0_f;
    }
    SECTION("a point on the hypotenuse carries weights summing to one") {
        target = Point3(0.5_f, 0.5_f, 0.0_f);
        expected_u = 0.5_f;
        expected_v = 0.5_f;
    }

    REQUIRE(tri.hit(ray_from_above(target.x(), target.y()), visible, rec));
    REQUIRE_THAT(widen(rec.u), WithinAbs(widen(expected_u), tolerance));
    REQUIRE_THAT(widen(rec.v), WithinAbs(widen(expected_v), tolerance));
}

TEST_CASE("a ray outside the triangle's edges misses", "[geometry][triangle]") {
    const Triangle tri = reference_triangle();
    HitRecord rec;

    Float x = 0.0_f;
    Float y = 0.0_f;

    SECTION("beyond the hypotenuse, where the weights sum above one") {
        x = 0.6_f;
        y = 0.6_f;
    }
    SECTION("past the v0-v2 edge, where the first weight is negative") {
        x = -0.1_f;
        y = 0.5_f;
    }
    SECTION("past the v0-v1 edge, where the second weight is negative") {
        x = 0.5_f;
        y = -0.1_f;
    }

    REQUIRE_FALSE(tri.hit(ray_from_above(x, y), visible, rec));
}

TEST_CASE("a ray parallel to the triangle's plane misses", "[geometry][triangle]") {
    const Triangle tri = reference_triangle();
    HitRecord rec;

    SECTION("offset from the plane") {
        const Ray r(Point3(0.25_f, 0.25_f, 1.0_f), Vec3(1.0_f, 0.0_f, 0.0_f));
        REQUIRE_FALSE(tri.hit(r, visible, rec));
    }
    SECTION("lying in the plane") {
        const Ray r(Point3(-1.0_f, 0.25_f, 0.0_f), Vec3(1.0_f, 0.0_f, 0.0_f));
        REQUIRE_FALSE(tri.hit(r, visible, rec));
    }
}

TEST_CASE("a degenerate triangle is never hit", "[geometry][triangle]") {
    HitRecord rec;

    SECTION("collinear vertices") {
        const Triangle tri(Point3(0.0_f, 0.0_f, 0.0_f), Point3(1.0_f, 0.0_f, 0.0_f), Point3(2.0_f, 0.0_f, 0.0_f), pt::MaterialRef{});
        REQUIRE_FALSE(tri.hit(ray_from_above(0.5_f, 0.0_f), visible, rec));
    }
    SECTION("coincident vertices") {
        const Triangle tri(v0, v0, v0, pt::MaterialRef{});
        REQUIRE_FALSE(tri.hit(ray_from_above(0.0_f, 0.0_f), visible, rec));
    }
}

TEST_CASE("hits outside the ray interval are rejected", "[geometry][triangle]") {
    const Triangle tri = reference_triangle();
    HitRecord rec;
    const Ray r = ray_from_above(0.25_f, 0.25_f); // hits at t = 1

    SECTION("the interval contains the hit") {
        REQUIRE(tri.hit(r, Interval(0.5_f, 2.0_f), rec));
    }
    SECTION("the interval ends before the hit") {
        REQUIRE_FALSE(tri.hit(r, Interval(0.001_f, 0.5_f), rec));
    }
    SECTION("the interval starts after the hit") {
        REQUIRE_FALSE(tri.hit(r, Interval(2.0_f, pt::infinity), rec));
    }
    SECTION("the triangle is behind the ray's origin") {
        const Ray away(Point3(0.25_f, 0.25_f, 1.0_f), Vec3(0.0_f, 0.0_f, 1.0_f));
        REQUIRE_FALSE(tri.hit(away, visible, rec));
    }
}

TEST_CASE("a reversed ray meets the triangle at exactly the negated distance", "[geometry][triangle]") {
    // A medium's boundary search asks whether a ray has a crossing behind its origin by sending the
    // reversed ray forward. That stands in for the line behind the origin only if the test is a mirror
    // image under a flipped direction: same verdict, distance negated, bit for bit. The coordinates are
    // inexact on purpose, so the arithmetic rounds and an agreement within tolerance would not pass.
    const Ray away(Point3(0.3_f, 0.2_f, 0.7_f), Vec3(0.1_f, -0.2_f, 1.3_f));
    const Ray reversed(away.origin(), -away.direction(), away.time());

    TriangleHit behind{};
    REQUIRE(intersect_triangle(away, Interval::universe, v0, v1, v2, behind));
    REQUIRE(behind.t < 0.0_f);

    TriangleHit mirrored{};
    REQUIRE(intersect_triangle(reversed, visible, v0, v1, v2, mirrored));
    REQUIRE(pt_test::same_bits(mirrored.t, -behind.t));
}

TEST_CASE("a triangle is hit from both sides and flips only the shading normal", "[geometry][triangle]") {
    const Triangle tri = reference_triangle();
    const Vec3 geometric_normal{0.0_f, 0.0_f, 1.0_f};
    HitRecord rec;

    SECTION("front face, hit from +z") {
        REQUIRE(tri.hit(ray_from_above(0.25_f, 0.25_f), visible, rec));
        REQUIRE(rec.front_face);
        require_vec_near(rec.normal, geometric_normal);
    }
    SECTION("back face, hit from -z") {
        const Ray r(Point3(0.25_f, 0.25_f, -1.0_f), Vec3(0.0_f, 0.0_f, 1.0_f));
        REQUIRE(tri.hit(r, visible, rec));
        REQUIRE_FALSE(rec.front_face);
        require_vec_near(rec.normal, -geometric_normal);
    }
}

TEST_CASE("the geometric normal follows the winding order, not the viewing side", "[geometry][triangle]") {
    // The test reports no normal: the fill forms it from the corners, and the winding alone decides its side.
    require_vec_near(pt::triangle_normal(v0, v1, v2), Vec3(0, 0, 1));
    require_vec_near(pt::triangle_normal(v0, v2, v1), Vec3(0, 0, -1));

    // Unit length whatever the triangle's size: a normal that kept the area would scale every dot product the
    // shading takes with it.
    const Vec3 large = pt::triangle_normal(Point3(0, 0, 0), Point3(300, 0, 0), Point3(0, 0, 200));
    require_near(large.length(), 1.0_f);
    require_vec_near(large, Vec3(0, -1, 0));
}

TEST_CASE("the bounding box encloses every vertex", "[geometry][triangle]") {
    SECTION("a triangle in general position") {
        const Triangle tri(Point3(1.0_f, 2.0_f, 3.0_f), Point3(-4.0_f, 5.0_f, 0.0_f), Point3(2.0_f, -1.0_f, 7.0_f), pt::MaterialRef{});
        const pt::Aabb bbox = tri.bounding_box();

        REQUIRE_THAT(widen(bbox.x.min), WithinAbs(-4.0, tolerance));
        REQUIRE_THAT(widen(bbox.x.max), WithinAbs(2.0, tolerance));
        REQUIRE_THAT(widen(bbox.y.min), WithinAbs(-1.0, tolerance));
        REQUIRE_THAT(widen(bbox.y.max), WithinAbs(5.0, tolerance));
        REQUIRE_THAT(widen(bbox.z.min), WithinAbs(0.0, tolerance));
        REQUIRE_THAT(widen(bbox.z.max), WithinAbs(7.0, tolerance));
    }
    SECTION("a planar triangle still has a non-empty box on the flat axis") {
        const pt::Aabb bbox = reference_triangle().bounding_box();
        REQUIRE(bbox.z.size() > 0.0_f);
    }
}

TEST_CASE("the hit record carries the triangle's material", "[geometry][triangle]") {
    // A ref no lookup follows: geometry never shades, and reads only the uv bit.
    const pt::TextureRef albedo{pt::TextureKind::solid_color, 0, false};
    pt::MaterialStore store;
    const pt::MaterialRef mat = store.add(pt::Lambertian{albedo});
    const Triangle tri(v0, v1, v2, mat);
    HitRecord rec;

    REQUIRE(tri.hit(ray_from_above(0.25_f, 0.25_f), visible, rec));
    REQUIRE(rec.mat == mat);
}

TEST_CASE("a small triangle is hit whatever the ray direction is scaled to", "[geometry][triangle]") {
    // det is proportional to the triangle's area times the length of the ray
    // direction, and this renderer feeds it all three: a camera ray carries the
    // focus distance, a bounce carries one, a light sample carries the distance to
    // the light. A millimetre of detail in a metre-sized scene used to disappear
    // for two of those three.
    constexpr Float leg = 0.001_f;
    const Point3 v_0(0, 0, 1);
    const Point3 v_1(leg, 0, 1);
    const Point3 v_2(0, leg, 1);
    const Point3 origin(leg / 4, leg / 4, 0);

    for (const Float length : {0.001_f, 1.0_f, 1000.0_f}) {
        TriangleHit hit;
        REQUIRE(intersect_triangle(Ray(origin, Vec3(0, 0, length)), visible, v_0, v_1, v_2, hit));
        require_near(hit.t, 1.0_f / length);
    }
}

TEST_CASE("a degenerate triangle is rejected", "[geometry][triangle]") {
    // Collinear vertices at any scale: the determinant is exactly zero, and the normal the fill would form
    // is a NaN. The rejection is what the guard is for; that it costs nothing on the hot path is why the
    // second guard, on the edges' cross product, runs only once a hit is otherwise accepted.
    for (const Float scale : {1.0_f, 1000.0_f}) {
        const Point3 v_0(scale, scale, 1);
        const Point3 v_1(scale + 1, scale, 1);
        const Point3 v_2(scale + 2, scale, 1);

        TriangleHit hit;
        REQUIRE_FALSE(intersect_triangle(Ray(Point3(scale + 1, scale, 0), Vec3(0, 0, 1)), visible, v_0, v_1, v_2, hit));
    }
}

TEST_CASE("a hit point is rebuilt from the vertices, not from t", "[geometry][triangle]") {
    // The quad's case for triangles: from ten thousand units away, r.at(t) lands
    // about a thousandth of a unit off the plane, while the barycentric point keeps
    // only the rounding of the vertices. Four ulps of the largest vertex coordinate.
    const Point3 a(-1, -1, 2);
    const Point3 b(1.5_f, -0.7_f, 2.6_f);
    const Point3 c(-0.6_f, 1.4_f, 1.5_f);
    const Triangle tilted(a, b, c, pt::MaterialRef{});
    const Vec3 n = unit_vector(cross(b - a, c - a));

    const double bound = 4.0 * widen(std::numeric_limits<Float>::epsilon()) * 2.6;
    pt::Sampler sampler = pt_test::make_sampler(14);

    for (int i = 0; i < 64; ++i) {
        const Float b1 = sampler.next_scalar(0.1_f, 0.45_f);
        const Float b2 = sampler.next_scalar(0.1_f, 0.45_f);
        const Point3 target = (1.0_f - b1 - b2) * a + b1 * b + b2 * c;
        const Point3 eye = target + 10'000.0_f * unit_vector(Vec3(sampler.next_scalar(-0.5_f, 0.5_f), sampler.next_scalar(-0.5_f, 0.5_f), 1));

        HitRecord rec;
        REQUIRE(tilted.hit(Ray(eye, target - eye), visible, rec));

        const double off_plane = widen(rec.p.x() - a.x()) * widen(n.x()) + widen(rec.p.y() - a.y()) * widen(n.y()) +
                                 widen(rec.p.z() - a.z()) * widen(n.z());
        REQUIRE(std::abs(off_plane) <= bound);

        // Covered by the conservative distance test instead of a margin.
        REQUIRE(rec.spawn_margin == 0.0_f);
    }
}

TEST_CASE("the conservative distance test is relative, not an epsilon", "[geometry][triangle]") {
    // Hits closer than their own rounding are rejected, but that bound scales with
    // the arithmetic of this query, so a genuine hit a ten-thousandth of a unit
    // away is still found. A fixed t_min of the kind this replaced would lose it.
    const Triangle tri = reference_triangle();
    HitRecord rec;

    REQUIRE(tri.hit(Ray(Point3(0.25_f, 0.25_f, 1.0e-4_f), Vec3(0, 0, -1)), visible, rec));
    REQUIRE_THAT(widen(rec.t), WithinAbs(1.0e-4, 1.0e-8));
}
