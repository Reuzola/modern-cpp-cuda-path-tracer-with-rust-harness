#pragma once
#include "pt/geometry/primitive_kind.hpp"
#include "pt/math/aabb.hpp"
#include "pt/math/interval.hpp"
#include "pt/math/ray.hpp"
#include "pt/math/sampler.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

// Boxes and rays for the tests that check a tree against a brute-force scan. Everything here is inline: this header
// is included by more than one translation unit. Every random vector is drawn one coordinate per statement, since the
// order a call evaluates its arguments in is unspecified and two compilers would otherwise draw different scenes.
namespace pt_test {

// Random boxes in [-10, 12]^3, each up to 2 wide on every axis. A side drawn at zero leaves the box flat on that
// axis, so Aabb's padding is part of what a tree carries.
[[nodiscard]] inline std::vector<pt::Aabb> random_boxes(int count, std::uint64_t seed) {
    pt::Sampler sampler{pt::sampler_seed(seed, 0, 0)};

    std::vector<pt::Aabb> boxes;
    boxes.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        const pt::Point3 corner = pt::Vec3::random(pt::Float{-10}, pt::Float{10}, sampler);
        const pt::Vec3 size = pt::Vec3::random(pt::Float{0}, pt::Float{2}, sampler);
        boxes.emplace_back(corner, corner + size);
    }
    return boxes;
}

// Kinds drawn independently of the boxes, so a build meets ranges of mixed kinds at every depth.
[[nodiscard]] inline std::vector<pt::PrimitiveKind> random_kinds(std::size_t count, std::uint64_t seed) {
    constexpr std::array all{pt::PrimitiveKind::sphere, pt::PrimitiveKind::quad, pt::PrimitiveKind::triangle, pt::PrimitiveKind::instance};
    pt::Sampler sampler{pt::sampler_seed(seed, 1, 0)};

    std::vector<pt::PrimitiveKind> kinds;
    kinds.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
        kinds.push_back(all[sampler.next_below(static_cast<std::uint32_t>(all.size()))]);
    return kinds;
}

[[nodiscard]] inline pt::Aabb union_of(std::span<const pt::Aabb> boxes) {
    pt::Aabb all;
    for (const pt::Aabb& box : boxes)
        all = pt::Aabb(all, box);
    return all;
}

// Exact: boxes that are only ever copied and unioned - min and max - must agree to the last bit.
[[nodiscard]] inline bool same_box(const pt::Aabb& a, const pt::Aabb& b) {
    return a.x.min == b.x.min && a.x.max == b.x.max && a.y.min == b.y.min && a.y.max == b.y.max && a.z.min == b.z.min &&
           a.z.max == b.z.max;
}

[[nodiscard]] inline pt::Vec3 reciprocal(const pt::Vec3& d) {
    return pt::Vec3(pt::Float{1} / d.x(), pt::Float{1} / d.y(), pt::Float{1} / d.z());
}

[[nodiscard]] inline pt::Float bounding_radius(const pt::Aabb& bounds) {
    return pt::Float{0.5} * pt::Vec3(bounds.x.size(), bounds.y.size(), bounds.z.size()).length();
}

[[nodiscard]] inline pt::Point3 random_point_in(pt::Sampler& sampler, const pt::Aabb& bounds) {
    const pt::Float x = sampler.next_scalar(bounds.x.min, bounds.x.max);
    const pt::Float y = sampler.next_scalar(bounds.y.min, bounds.y.max);
    const pt::Float z = sampler.next_scalar(bounds.z.min, bounds.z.max);
    return pt::Point3(x, y, z);
}

// Origin on a shell around the scene, aimed at a random interior point: most of these hit.
[[nodiscard]] inline pt::Ray ray_into_scene(pt::Sampler& sampler, const pt::Aabb& bounds) {
    const pt::Point3 origin = bounds.centroid() + pt::Float{2} * bounding_radius(bounds) * pt::random_unit_vector(sampler);
    const pt::Point3 target = random_point_in(sampler, bounds);
    return pt::Ray(origin, target - origin); // Not normalised: the engine's rays are not either.
}

// Origin inside the scene: exercises the ray_t.min side of the slab test, and leaves part of the boxes behind the ray.
[[nodiscard]] inline pt::Ray ray_inside_scene(pt::Sampler& sampler, const pt::Aabb& bounds) {
    const pt::Point3 origin = random_point_in(sampler, bounds);
    return pt::Ray(origin, pt::random_unit_vector(sampler));
}

// Aimed outwards from outside: the root box rejects it before any node is read.
[[nodiscard]] inline pt::Ray ray_away_from_scene(pt::Sampler& sampler, const pt::Aabb& bounds) {
    const pt::Vec3 outward = pt::random_unit_vector(sampler);
    return pt::Ray(bounds.centroid() + pt::Float{2} * bounding_radius(bounds) * outward, outward);
}

// The brute-force answer: the nearest entry distance of any box, narrowing as it goes, as a leaf test would.
[[nodiscard]] inline std::optional<pt::Float> nearest_box(std::span<const pt::Aabb> boxes, const pt::Ray& r, const pt::Vec3& inv_dir,
                                                          pt::Interval ray_t) {
    std::optional<pt::Float> nearest;
    for (const pt::Aabb& box : boxes) {
        if (const std::optional<pt::Float> t = box.intersect(r.origin(), inv_dir, ray_t)) {
            nearest = t;
            ray_t.max = *t;
        }
    }
    return nearest;
}

} // namespace pt_test
