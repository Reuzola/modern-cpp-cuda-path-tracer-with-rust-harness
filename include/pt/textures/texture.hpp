#pragma once
#include "pt/math/color.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include "pt/textures/texture_ref.hpp"
#include <concepts>

namespace pt {

// What a texture is: a colour for where a surface was met - its u and v, and
// the point - or the name of the texture that gives one. Not required to be
// trivially copyable: an image owns its pixels, which a device keeps in a
// texture object of its own rather than in the record.

// Answers a lookup with a colour of its own.
template <typename T>
concept LeafTexture = requires(const T& texture, Float u, Float v, const Point3& p) {
    { texture.value(u, v, p) } -> std::same_as<Color>;
    { texture.reads_uv() } noexcept -> std::same_as<bool>;
};

// Answers a lookup by naming the texture that answers it: which child, and nothing else.
template <typename T>
concept SelectorTexture = requires(const T& texture, const Point3& p) {
    { texture.pick(p) } noexcept -> std::same_as<TextureRef>;
    { texture.reads_uv() } noexcept -> std::same_as<bool>;
};

template <typename T>
concept Texture = LeafTexture<T> || SelectorTexture<T>;

} // namespace pt
