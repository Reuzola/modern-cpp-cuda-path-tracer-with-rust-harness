#include "pt/textures/checker_texture.hpp"
#include "pt/math/vec3.hpp"
#include "pt/textures/texture_ref.hpp"
#include <cmath>

namespace pt {

TextureRef CheckerTexture::pick(const Point3& p) const noexcept {
    const int x_cell = static_cast<int>(std::floor(inv_scale_ * p.x()));
    const int y_cell = static_cast<int>(std::floor(inv_scale_ * p.y()));
    const int z_cell = static_cast<int>(std::floor(inv_scale_ * p.z()));
    const int sum_cells = x_cell + y_cell + z_cell;

    return sum_cells % 2 == 0 ? even_ : odd_;
}

} // namespace pt
