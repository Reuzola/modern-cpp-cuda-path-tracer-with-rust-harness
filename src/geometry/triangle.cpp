#include "pt/geometry/triangle.hpp"
#include "pt/math/aabb.hpp"
#include "pt/math/interval.hpp"
#include "pt/math/ray.hpp"
#include "pt/math/robust.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include <cmath>

namespace pt {

namespace {

// gamma(4) is the smallest order that left no self-hit in randomized
// tests on large tilted triangles near the origin; doubled for headroom.
constexpr int t_error_order = 8;

} // namespace

Vec3 triangle_normal(const Point3& v0, const Point3& v1, const Point3& v2) noexcept {
    const Vec3 normal = cross(v1 - v0, v2 - v0);
    return normal / std::sqrt(normal.length_squared());
}

// Uses an out-parameter over std::optional to eliminate hot-path allocation/padding overhead.
bool intersect_triangle(const Ray& r, const Interval& ray_t, const Point3& v0,
                        const Point3& v1, const Point3& v2, TriangleHit& out) noexcept {
    // Moller-Trumbore: solves for (t, b1, b2) by Cramer's rule, without ever forming
    // the plane equation. Two-sided - the sign of the determinant is not tested.

    const Vec3 e1 = v1 - v0;
    const Vec3 e2 = v2 - v0;
    const Vec3 pvec = cross(r.direction(), e2);

    const Float det = dot(e1, pvec);

    // Only det == 0 is rejected; scale dependence makes fixed thresholds arbitrary.
    // Near-zero values blow up barycentrics and fail downstream range checks,
    // while any resulting NaNs are safely caught by the interval test.
    if (det == 0) return false;
    const Float inv_det = 1.0_f / det;

    const Vec3 tvec = r.origin() - v0;
    const Float b1 = dot(tvec, pvec) * inv_det;
    if (b1 < 0 || b1 > 1) return false;

    const Vec3 qvec = cross(tvec, e1);
    const Float b2 = dot(r.direction(), qvec) * inv_det;
    if (b2 < 0 || b1 + b2 > 1) return false;

    const Float t = dot(e2, qvec) * inv_det;
    if (!ray_t.surrounds(t)) return false;

    // Conservative distance test (after PBRT 6.8.4): t's numerator rounds terms the size of
    // |e2| . (|tvec| x |e1|), and the division scales that by 1/|det| - the factor a sliver
    // inflates. A hit no farther than its own rounding cannot be told from the surface the ray
    // left; the bound is relative to this query, never a fixed t_min.
    // Compared by magnitude, so the test is a mirror image under a reversed direction: a medium's
    // boundary search asks the reversed ray what lies behind an origin and relies on the same verdict.
    const Float t_error = gamma(t_error_order) * dot(component_abs(e2), abs_cross(tvec, e1)) * std::fabs(inv_det);
    if (std::fabs(t) <= t_error) return false;

    // A zero-area triangle has no normal for the fill to form; rejected here, by the edges the fill will
    // form it from, so nothing the test accepts can fail there.
    if (!(cross(e1, e2).length_squared() > 0)) return false; // NaN-safe: catches zero area and underflow

    out.t = t;
    out.b1 = b1;
    out.b2 = b2;
    return true;
}

Aabb triangle_bounds(const Point3& v0, const Point3& v1, const Point3& v2) noexcept {
    const Point3 min_corner(
        std::fmin(v0.x(), std::fmin(v1.x(), v2.x())),
        std::fmin(v0.y(), std::fmin(v1.y(), v2.y())),
        std::fmin(v0.z(), std::fmin(v1.z(), v2.z())));
    const Point3 max_corner(
        std::fmax(v0.x(), std::fmax(v1.x(), v2.x())),
        std::fmax(v0.y(), std::fmax(v1.y(), v2.y())),
        std::fmax(v0.z(), std::fmax(v1.z(), v2.z())));

    return Aabb(min_corner, max_corner);
}

} // namespace pt
