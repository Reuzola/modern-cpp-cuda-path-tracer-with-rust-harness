#pragma once
#include "pt/geometry/bvh.hpp"
#include "pt/geometry/top_level_bvh.hpp"
#include "pt/materials/material_ref.hpp"
#include "pt/math/aabb.hpp"
#include "pt/math/interval.hpp"
#include "pt/math/scalar.hpp"
#include <optional>

namespace pt {

class Ray;
class Sampler;
struct HitRecord;

class ConstantMedium final {
public:
    // The boundary is a tree of its own, never part of the world: a volume is not a surface.
    // It must enclose a closed convex volume: a ray is inside between its nearest crossings behind and ahead.
    ConstantMedium(TopLevelBvh boundary, Float density, MaterialRef phase_function);

    // The distance along r to a scattering event inside ray_t, or nothing when the ray misses the volume or crosses
    // its part of ray_t unscattered. Draws once whenever that part is not empty. Fills no record: a nearer event, in
    // another medium or on a surface, may still take its place.
    [[nodiscard]] std::optional<Float> sample_distance(const Ray& r, const Interval& ray_t, Sampler& sampler) const;

    // Writes the record of a scattering event at t along r: a point with no surface, and the phase function.
    void fill(const Ray& r, Float t, HitRecord& rec) const noexcept;

    // The box the boundary fits in: no ray is inside the volume anywhere outside it.
    [[nodiscard]] Aabb bounding_box() const noexcept { return boundary_.bounding_box(); }

    // Whether the boundary holds no surface at all, so that no ray is ever inside.
    [[nodiscard]] bool empty() const noexcept { return boundary_.topology().empty(); }

private:
    TopLevelBvh boundary_;
    Float neg_inv_density_{};
    MaterialRef phase_function_{};

    // The part of r's forward half that lies in the volume: from the origin when r starts inside, from where it
    // enters otherwise; nothing when the volume is not ahead of it.
    [[nodiscard]] std::optional<Interval> inside(const Ray& r) const noexcept;
};

// The settings a medium's boundary is built with, given the world's: a node visit at twice the price. The world's
// prices are for one closest-hit walk. A line that crosses a boundary walks its tree two or three times, ahead and
// behind, unless the tree is one leaf, which is scanned once; the price is what keeps a box in that leaf.
[[nodiscard]] BvhBuildSettings boundary_build_settings(const BvhBuildSettings& world) noexcept;

} // namespace pt
