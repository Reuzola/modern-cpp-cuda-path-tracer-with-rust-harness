#pragma once
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include "pt/textures/texture.hpp"
#include "pt/textures/texture_ref.hpp"

namespace pt {

class CheckerTexture {
public:
    // Picks its cell from the point and leaves the lookup to the child it picked, so it reads uv exactly when a child does.
    CheckerTexture(Float scale, TextureRef even, TextureRef odd) noexcept
        : inv_scale_(1.0_f / scale), even_(even), odd_(odd) {}

    [[nodiscard]] TextureRef pick(const Point3& p) const noexcept;

    [[nodiscard]] bool reads_uv() const noexcept { return even_.reads_uv() || odd_.reads_uv(); }

    [[nodiscard]] TextureRef even() const noexcept { return even_; }

    [[nodiscard]] TextureRef odd() const noexcept { return odd_; }

private:
    Float inv_scale_{};
    TextureRef even_{};
    TextureRef odd_{};
};

static_assert(SelectorTexture<CheckerTexture>);

} // namespace pt
