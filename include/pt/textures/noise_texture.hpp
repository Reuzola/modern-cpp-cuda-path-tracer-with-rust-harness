#pragma once
#include "pt/math/color.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include "pt/textures/perlin.hpp"
#include "pt/textures/texture.hpp"

namespace pt {

class Sampler;

class NoiseTexture {
public:
    NoiseTexture(Float scale, Sampler& sampler) noexcept : noise_(sampler), scale_(scale) {}

    [[nodiscard]] Color value(Float u, Float v, const Point3& p) const;

    [[nodiscard]] constexpr bool reads_uv() const noexcept { return false; }

private:
    Perlin noise_;
    Float scale_{};
};

static_assert(LeafTexture<NoiseTexture>);

} // namespace pt
