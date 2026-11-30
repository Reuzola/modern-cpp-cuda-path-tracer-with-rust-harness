#pragma once
#include "pt/math/color.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include "pt/textures/texture.hpp"

namespace pt {

class SolidColor {
public:
    explicit SolidColor(const Color& albedo) noexcept : albedo_(albedo) {}
    SolidColor(Float r, Float g, Float b) noexcept : SolidColor(Color(r, g, b)) {}

    [[nodiscard]] Color value(Float u, Float v, const Point3& p) const;

    [[nodiscard]] constexpr bool reads_uv() const noexcept { return false; }

private:
    Color albedo_;
};

static_assert(LeafTexture<SolidColor>);

} // namespace pt
