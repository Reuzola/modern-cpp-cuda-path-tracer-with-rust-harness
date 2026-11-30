#pragma once
#include "pt/core/hit_record.hpp"
#include "pt/materials/material.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include "pt/textures/texture_ref.hpp"
#include <optional>

namespace pt {

class TextureStore;
class Sampler;

class Lambertian {
public:
    explicit Lambertian(TextureRef albedo) noexcept : albedo_(albedo) {}

    [[nodiscard]] std::optional<ScatterRecord> scatter(const Vec3&, const HitRecord& rec, const TextureStore& textures, Sampler&) const;

    [[nodiscard]] Float scattering_pdf(const Vec3& incoming, const HitRecord& rec, const Vec3& scattered) const;

    [[nodiscard]] bool reads_uv() const noexcept { return albedo_.reads_uv(); }

private:
    TextureRef albedo_{};
};

// Fails here, at the type, rather than at whichever store first holds it.
static_assert(Material<Lambertian>);

} // namespace pt
