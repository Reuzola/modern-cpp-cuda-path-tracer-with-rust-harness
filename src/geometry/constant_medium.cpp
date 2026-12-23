#include "pt/geometry/constant_medium.hpp"
#include "pt/core/hit_record.hpp"
#include "pt/geometry/bvh.hpp"
#include "pt/geometry/primitive_store.hpp"
#include "pt/geometry/top_level_bvh.hpp"
#include "pt/materials/material_ref.hpp"
#include "pt/math/constants.hpp"
#include "pt/math/interval.hpp"
#include "pt/math/ray.hpp"
#include "pt/math/sampler.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace pt {

ConstantMedium::ConstantMedium(TopLevelBvh boundary, Float density, MaterialRef phase_function)
    : boundary_(std::move(boundary)), neg_inv_density_(-1.0_f / density), phase_function_(phase_function) {}

std::optional<Float> ConstantMedium::sample_distance(const Ray& r, const Interval& ray_t, Sampler& sampler) const {
    const std::optional<Interval> part = inside(r);
    if (!part) return std::nullopt;

    const Float t_enter = std::max(part->min, ray_t.min);
    const Float t_exit = std::min(part->max, ray_t.max);

    if (t_enter >= t_exit) return std::nullopt;

    const Float ray_length = r.direction().length();
    const Float distance_inside_boundary = (t_exit - t_enter) * ray_length;
    const Float hit_distance = neg_inv_density_ * std::log(sampler.next_scalar_positive());
    if (hit_distance > distance_inside_boundary) return std::nullopt;

    return t_enter + hit_distance / ray_length;
}

void ConstantMedium::fill(const Ray& r, Float t, HitRecord& rec) const noexcept {
    rec.t = t;
    rec.p = r.at(t);
    rec.normal = Vec3(1, 0, 0);

    // No surface here: a zero normal tells spawn_ray to leave the point alone.
    rec.geometric_normal = Vec3();
    rec.spawn_margin = 0.0_f;
    rec.front_face = true;

    // A phase function may read a texture, and a volume has no surface coordinates to give it.
    rec.u = 0.0_f;
    rec.v = 0.0_f;
    rec.mat = phase_function_;
}

std::optional<Interval> ConstantMedium::inside(const Ray& r) const noexcept {
    const LineCrossings crossings = boundary_.crossings(r);
    if (crossings.ahead == infinity) return std::nullopt;

    // Crossed behind the origin as well as ahead of it: the origin is inside, and the span starts there.
    if (crossings.behind) return Interval(0.0_f, crossings.ahead);

    if (crossings.past_ahead == infinity) return std::nullopt;

    // Outside, so the first crossing ahead is the entry and the next one the exit. One crossing alone is an
    // open surface or a tangent, and holds nothing.
    return Interval(crossings.ahead, crossings.past_ahead);
}

BvhBuildSettings boundary_build_settings(const BvhBuildSettings& world) noexcept {
    BvhBuildSettings settings = world;
    settings.traversal_cost *= 2.0_f;
    return settings;
}

} // namespace pt
