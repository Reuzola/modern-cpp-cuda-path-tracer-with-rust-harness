#include "pt/materials/diffuse_light.hpp"
#include "pt/core/hit_record.hpp"
#include "pt/materials/material.hpp"
#include "pt/math/color.hpp"
#include "pt/math/sampler.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include "pt/textures/texture_store.hpp"
#include <optional>

namespace pt {

std::optional<ScatterRecord> DiffuseLight::scatter(const Vec3&, const HitRecord&, const TextureStore&, Sampler&) const {
    return std::nullopt;
}

Color DiffuseLight::emitted(const Vec3&, const HitRecord& rec, const TextureStore& textures) const {
    if (!rec.front_face) return Color(0.0_f, 0.0_f, 0.0_f);
    return textures.value(emission_, rec.u, rec.v, rec.p);
}

} // namespace pt
