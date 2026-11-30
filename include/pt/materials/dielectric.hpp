#pragma once
#include "pt/core/hit_record.hpp"
#include "pt/materials/material.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include <optional>

namespace pt {

class TextureStore;
class Sampler;

class Dielectric {
public:
    explicit Dielectric(Float refraction_index) noexcept : refraction_index_(refraction_index) {}

    [[nodiscard]] std::optional<ScatterRecord> scatter(const Vec3& incoming, const HitRecord& rec, const TextureStore&, Sampler& sampler) const;

    [[nodiscard]] constexpr bool reads_uv() const noexcept { return false; }

private:
    Float refraction_index_{};

    [[nodiscard]] static Float reflectance(Float cosine, Float refraction_index);
};

// Fails here, at the type, rather than at whichever store first holds it.
static_assert(Material<Dielectric>);

} // namespace pt
