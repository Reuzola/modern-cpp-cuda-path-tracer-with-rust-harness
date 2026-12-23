#pragma once
#include "pt/math/constants.hpp"
#include "pt/math/interval.hpp"
#include "pt/math/robust.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include <algorithm>
#include <limits>
#include <optional>
#include <utility>

namespace pt {

class Aabb {
public:
    Interval x, y, z;

    // How far every slab test widens the distance at which a ray leaves a box; intersect() says why.
    static constexpr Float exit_widening = 1.0_f + 2.0_f * gamma(3);

    constexpr Aabb() noexcept = default;
    constexpr Aabb(const Interval& x_range, const Interval& y_range, const Interval& z_range) noexcept
        : x(x_range), y(y_range), z(z_range) { pad_to_minimums(); }

    constexpr Aabb(const Point3& a, const Point3& b) noexcept {
        x = (a[0] <= b[0]) ? Interval(a[0], b[0]) : Interval(b[0], a[0]);
        y = (a[1] <= b[1]) ? Interval(a[1], b[1]) : Interval(b[1], a[1]);
        z = (a[2] <= b[2]) ? Interval(a[2], b[2]) : Interval(b[2], a[2]);
        pad_to_minimums();
    }

    constexpr Aabb(const Aabb& box0, const Aabb& box1) noexcept : x(box0.x, box1.x), y(box0.y, box1.y), z(box0.z, box1.z) {}

    [[nodiscard]] constexpr const Interval& axis_interval(int n) const noexcept {
        if (n == 1) return y;
        if (n == 2) return z;
        return x;
    }

    [[nodiscard]] constexpr int longest_axis() const noexcept {
        if (x.size() > y.size()) return x.size() > z.size() ? 0 : 2;
        return y.size() > z.size() ? 1 : 2;
    }

    // Surface area of the box, the geometric term in the SAH cost function: the probability that a random ray hitting
    // a node also hits a child is the ratio of their areas. Returns 0 for the default-constructed (empty) box.
    [[nodiscard]] constexpr Float surface_area() const noexcept {
        const Float dx = std::max(Float{0}, x.size());
        const Float dy = std::max(Float{0}, y.size());
        const Float dz = std::max(Float{0}, z.size());
        return 2.0_f * (dx * dy + dy * dz + dz * dx);
    }

    // Midpoint of the box. Undefined for the empty box: the SAH builder only asks for centroids of real primitive bounds.
    [[nodiscard]] constexpr Point3 centroid() const noexcept {
        return Point3((x.min + x.max) / 2.0_f, (y.min + y.max) / 2.0_f, (z.min + z.max) / 2.0_f);
    }

    // Slab test using precomputed `inv_dir`. Returns the entry distance on hit
    // (clamped to `ray_t.min` if starting inside) for BVH sorting, or nullopt on miss.
    // Conservative by design: edge cases may yield false accepts, never false rejects.
    [[nodiscard]] constexpr std::optional<Float> intersect(const Point3& origin, const Vec3& inv_dir, Interval ray_t) const noexcept {
        for (int axis = 0; axis < 3; axis++) {
            const Interval& ax = axis_interval(axis);
            const Float inv = inv_dir[axis];

            Float t_near = (ax.min - origin[axis]) * inv;
            Float t_far = (ax.max - origin[axis]) * inv;

            // Ordered by the sign of the reciprocal rather than by comparing the two distances. A
            // zero direction component with the origin on one of that axis's faces makes 0 * inf a
            // NaN, and NaN loses every comparison, so a distance-based test takes the wrong branch
            // and rejects a box the ray actually touches. The sign is never NaN, but the NaN can
            // still land on either side - which one depends on the face and on the sign of the zero.
            // Both bound updates below are comparisons a NaN fails, so either way its bound is left
            // alone: the box stays conservatively accepted and the primitive test decides. A
            // vectorized version must keep that: min/max instructions are not symmetric in NaN, so
            // their operand order has to leave the old bound on a NaN lane.
            if (inv < 0) std::swap(t_near, t_far);

            // Both distances carry up to gamma(3) of relative error, so the computed exit can
            // fall short of the true one and reject a box the exact arithmetic keeps - the
            // crack along a shared face between two boxes. Widening the exit by twice that
            // bound covers the error on both ends (PBRT 6.8.2, Ize 2013). Only ahead of the
            // origin: scaling a negative t_far moves it away from zero and narrows the box,
            // so no query reaches behind its origin; bvh_closest_hit asserts it.
            t_far *= exit_widening;
            if (t_near > ray_t.min) ray_t.min = t_near;
            if (t_far < ray_t.max) ray_t.max = t_far;

            // Strict: equality (t_near == t_far) is a genuine tangent hit, and this
            // test promises never to reject one.
            if (ray_t.max < ray_t.min) return std::nullopt;
        }
        return ray_t.min;
    }

private:
    [[nodiscard]] static constexpr Interval padded(const Interval& ax) noexcept {
        // A planar primitive has one slab of zero width, and both the SAH and the slab
        // test need it to have some. Floor: near the origin a relative pad shrinks to
        // nothing. Scale: eight units in the last place of the coordinate itself, which
        // is what a fixed pad fails to be at both ends - 100,000 ulps wide at 0.01, and rounded
        // away to nothing past 8192, leaving exactly the degenerate slab it was added to remove.
        constexpr Float min_padding = 0.0001_f;
        constexpr Float relative_padding = 8.0_f * std::numeric_limits<Float>::epsilon();

        const Float abs_min = ax.min < 0 ? -ax.min : ax.min;
        const Float abs_max = ax.max < 0 ? -ax.max : ax.max;

        const Float magnitude = std::max(abs_min, abs_max);
        const Float delta = std::max(min_padding, relative_padding * magnitude);

        return ax.size() < delta ? ax.expand(delta) : ax;
    }

    constexpr void pad_to_minimums() noexcept {
        x = padded(x);
        y = padded(y);
        z = padded(z);
    }
};

[[nodiscard]] constexpr Aabb operator+(const Aabb& box, const Vec3& offset) noexcept {
    return Aabb(box.x + offset.x(), box.y + offset.y(), box.z + offset.z());
}

[[nodiscard]] constexpr Aabb operator+(const Vec3& offset, const Aabb& box) noexcept {
    return box + offset;
}

// Contract guards: these fail the build if a member below silently loses constexpr.
static_assert(Aabb(Point3(-1, -1, -1), Point3(1, 1, 1)).centroid().x() == 0.0_f);
static_assert(Aabb(Point3(-1, -1, -1), Point3(1, 1, 1)).surface_area() == 24.0_f);
static_assert(Aabb(Point3(-1, -1, -1), Point3(1, 1, 1)).intersect(Point3(-3, 0, 0), Vec3(1.0_f, infinity, infinity), Interval(0.0_f, infinity)) == 2.0_f);

} // namespace pt
