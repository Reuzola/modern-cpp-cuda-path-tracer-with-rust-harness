#pragma once
#include "pt/core/hit_record.hpp"
#include "pt/materials/material.hpp"
#include "pt/math/color.hpp"
#include "pt/math/vec3.hpp"
#include "pt/textures/texture_ref.hpp"
#include <optional>

namespace pt {

class TextureStore;
class Sampler;

class DiffuseLight {
public:
    explicit DiffuseLight(TextureRef emission) noexcept : emission_(emission) {}

    [[nodiscard]] std::optional<ScatterRecord> scatter(const Vec3&, const HitRecord&, const TextureStore&, Sampler&) const;

    [[nodiscard]] Color emitted(const Vec3&, const HitRecord& rec, const TextureStore& textures) const;

    [[nodiscard]] bool reads_uv() const noexcept { return emission_.reads_uv(); }

private:
    TextureRef emission_{};
};

// Fails here, at the type, rather than at whichever store first holds it.
static_assert(Material<DiffuseLight>);

} // namespace pt
