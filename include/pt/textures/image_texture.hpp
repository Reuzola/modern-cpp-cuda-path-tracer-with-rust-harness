#pragma once
#include "pt/io/image_loader.hpp"
#include "pt/math/color.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include "pt/textures/texture.hpp"
#include <string>

namespace pt {

class ImageTexture {
public:
    explicit ImageTexture(const std::string& filename) : image_(filename) {}

    [[nodiscard]] Color value(Float u, Float v, const Point3& p) const;

    [[nodiscard]] constexpr bool reads_uv() const noexcept { return true; }

private:
    ImageLoader image_;
};

static_assert(LeafTexture<ImageTexture>);

} // namespace pt
