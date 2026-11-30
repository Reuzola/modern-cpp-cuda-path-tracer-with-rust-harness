#pragma once
#include "pt/math/color.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include "pt/textures/checker_texture.hpp"
#include "pt/textures/image_texture.hpp"
#include "pt/textures/noise_texture.hpp"
#include "pt/textures/solid_color.hpp"
#include "pt/textures/texture_ref.hpp"
#include "pt/util/unreachable.hpp"
#include <cassert>
#include <functional>
#include <vector>

namespace pt {

// Owns every texture of a scene, each kind in an array of its own, and answers a lookup through
// a ref: selectors are followed to the leaf that answers, which is reached with a switch on its kind.
// Solid colours are answered inline, every other kind through one out-of-line call.
class TextureStore {
public:
    [[nodiscard]] TextureRef add(const SolidColor& texture);
    [[nodiscard]] TextureRef add(const CheckerTexture& texture);
    [[nodiscard]] TextureRef add(const NoiseTexture& texture);
    [[nodiscard]] TextureRef add(ImageTexture&& texture); // An image owns its pixels, so it is moved in.

    // Calls f with the texture ref names, as its own type. Every kind is a case and there is no
    // default, so a kind added to the enum and missed here is a compiler warning.
    template <typename F>
    [[nodiscard]] decltype(auto) visit(TextureRef ref, F&& f) const;

    [[nodiscard]] Color value(TextureRef ref, Float u, Float v, const Point3& p) const;

private:
    std::vector<SolidColor> solid_colors_;
    std::vector<CheckerTexture> checkers_;
    std::vector<NoiseTexture> noises_;
    std::vector<ImageTexture> images_;

    [[nodiscard]] bool contains(TextureRef ref) const noexcept;

    // Every other kind, out of line: a selector chain, a noise or an image needs registers and calls of its
    // own, and inlined into a material it would make the material too large to inline into the integrator.
    // One call, paid only where such a texture is looked up.
    [[gnu::noinline, nodiscard]] Color lookup(TextureRef ref, Float u, Float v, const Point3& p) const;
};

template <typename F>
decltype(auto) TextureStore::visit(TextureRef ref, F&& f) const {
    switch (ref.kind()) {
    case TextureKind::solid_color:
        assert(ref.index() < solid_colors_.size());
        return std::invoke(std::forward<F>(f), solid_colors_[ref.index()]);
    case TextureKind::checker:
        assert(ref.index() < checkers_.size());
        return std::invoke(std::forward<F>(f), checkers_[ref.index()]);
    case TextureKind::noise:
        assert(ref.index() < noises_.size());
        return std::invoke(std::forward<F>(f), noises_[ref.index()]);
    case TextureKind::image:
        assert(ref.index() < images_.size());
        return std::invoke(std::forward<F>(f), images_[ref.index()]);
    }

    unreachable();
}

inline Color TextureStore::value(TextureRef ref, Float u, Float v, const Point3& p) const {
    // The common case, answered where the material asks: one load, and nothing the caller has to make room for.
    if (ref.kind() == TextureKind::solid_color) {
        assert(ref.index() < solid_colors_.size());
        return solid_colors_[ref.index()].value(u, v, p);
    }
    return lookup(ref, u, v, p);
}

} // namespace pt
