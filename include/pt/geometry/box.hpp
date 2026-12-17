#pragma once
#include "pt/core/hittable.hpp"
#include "pt/geometry/quad.hpp"
#include "pt/materials/material_ref.hpp"
#include "pt/math/vec3.hpp"
#include "pt/util/arena.hpp"
#include <array>

namespace pt {

// A box's six faces, which live in the arena so a level can take them in as six quads.
// A value that names the faces; it owns none of them.
struct BoxFaces {
    std::array<const Quad*, 6> faces{};
};

// An axis-aligned box as six quads. The corners may come in either order.
[[nodiscard]] BoxFaces box(Arena<Hittable>& arena, const Point3& a, const Point3& b, MaterialRef mat);

} // namespace pt
