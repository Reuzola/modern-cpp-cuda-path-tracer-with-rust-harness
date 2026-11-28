#pragma once
#include "pt/core/hit_record.hpp"
#include "pt/materials/material.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include "pt/textures/texture.hpp"
#include <optional>

namespace pt {

class Sampler;

class Lambertian {
public:
    explicit Lambertian(const Texture* tex) noexcept : tex_(tex) {}

    [[nodiscard]] std::optional<ScatterRecord> scatter(const Vec3& incoming, const HitRecord& rec, Sampler& sampler) const;

    [[nodiscard]] Float scattering_pdf(const Vec3& incoming, const HitRecord& rec, const Vec3& scattered) const;

    [[nodiscard]] bool reads_uv() const noexcept { return texture_reads_uv(tex_); }

private:
    const Texture* tex_;
};

// Fails here, at the type, rather than at whichever store first holds it.
static_assert(Material<Lambertian>);

} // namespace pt
