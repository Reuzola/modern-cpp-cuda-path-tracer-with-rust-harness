#pragma once
#include "pt/core/hit_record.hpp"
#include "pt/materials/material.hpp"
#include "pt/math/color.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include <optional>

namespace pt {

class TextureStore;
class Sampler;

class Metal {
public:
    explicit Metal(const Color& albedo, Float fuzz);

    [[nodiscard]] std::optional<ScatterRecord> scatter(const Vec3& incoming, const HitRecord& rec, const TextureStore&, Sampler& sampler) const;

    [[nodiscard]] constexpr bool reads_uv() const noexcept { return false; }

private:
    Color albedo_;
    Float fuzz_{};
};

// Fails here, at the type, rather than at whichever store first holds it.
static_assert(Material<Metal>);

} // namespace pt
