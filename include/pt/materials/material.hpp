#pragma once
#include "pt/math/color.hpp"
#include "pt/math/vec3.hpp"
#include "pt/sampling/pdf_variant.hpp"
#include <concepts>
#include <optional>
#include <type_traits>
#include <variant>

namespace pt {

class TextureStore;
class Sampler;
struct HitRecord;

// A single direction, with no density to divide by. Only the direction: which side of the surface the bounce
// leaves from depends on it and is the integrator's to decide, and the path's time is the path's.
struct SpecularBounce {
    Vec3 direction;
};

struct DiffuseBounce {
    PdfVariant sampling_pdf;
};

struct ScatterRecord {
    Color attenuation;
    std::variant<SpecularBounce, DiffuseBounce> bounce;
};

// What a surface or a medium does to light, judged from directions alone: `incoming` is the direction
// of the ray that arrived, pointing at the point and of any length. Rays - where a bounce starts, when
// it happens - belong to the integrator. Plain data, so an array of one kind is a device buffer as it is.
// Emission and a density are optional: a kind that has neither does not declare them, and the store
// answers black and zero for it. Textures are looked up through the store the material is handed.
template <typename M>
concept Material = std::is_trivially_copyable_v<M> &&
                   requires(const M& material, const Vec3& incoming, const HitRecord& rec, const TextureStore& textures, Sampler& sampler) {
                       { material.scatter(incoming, rec, textures, sampler) } -> std::same_as<std::optional<ScatterRecord>>;
                       { material.reads_uv() } noexcept -> std::same_as<bool>;
                   };

} // namespace pt
