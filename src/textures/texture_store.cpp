#include "pt/textures/texture_store.hpp"
#include "pt/textures/checker_texture.hpp"
#include "pt/textures/image_texture.hpp"
#include "pt/textures/noise_texture.hpp"
#include "pt/textures/solid_color.hpp"
#include "pt/textures/texture_ref.hpp"
#include "pt/util/unreachable.hpp"
#include <cassert>
#include <cstdint>
#include <utility>

namespace pt {

TextureRef TextureStore::add(const SolidColor& texture) {
    assert(solid_colors_.size() <= TextureRef::max_index);
    const std::uint32_t index = static_cast<std::uint32_t>(solid_colors_.size());
    solid_colors_.push_back(texture);
    return TextureRef(TextureKind::solid_color, index, texture.reads_uv());
}

TextureRef TextureStore::add(const CheckerTexture& texture) {
    // Children come first: what makes the chain a value() follows finite.
    assert(contains(texture.even()) && contains(texture.odd()));
    assert(checkers_.size() <= TextureRef::max_index);
    const std::uint32_t index = static_cast<std::uint32_t>(checkers_.size());
    checkers_.push_back(texture);
    return TextureRef(TextureKind::checker, index, texture.reads_uv());
}

TextureRef TextureStore::add(const NoiseTexture& texture) {
    assert(noises_.size() <= TextureRef::max_index);
    const std::uint32_t index = static_cast<std::uint32_t>(noises_.size());
    noises_.push_back(texture);
    return TextureRef(TextureKind::noise, index, texture.reads_uv());
}

TextureRef TextureStore::add(ImageTexture&& texture) {
    assert(images_.size() <= TextureRef::max_index);
    const std::uint32_t index = static_cast<std::uint32_t>(images_.size());
    const bool reads_uv = texture.reads_uv(); // Read before the move below.
    images_.push_back(std::move(texture));
    return TextureRef(TextureKind::image, index, reads_uv);
}

bool TextureStore::contains(TextureRef ref) const noexcept {
    switch (ref.kind()) {
    case TextureKind::solid_color: return ref.index() < solid_colors_.size();
    case TextureKind::checker: return ref.index() < checkers_.size();
    case TextureKind::noise: return ref.index() < noises_.size();
    case TextureKind::image: return ref.index() < images_.size();
    }

    unreachable();
}

} // namespace pt
