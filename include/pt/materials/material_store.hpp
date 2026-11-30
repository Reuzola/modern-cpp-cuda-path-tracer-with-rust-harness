#pragma once
#include "pt/core/hit_record.hpp"
#include "pt/materials/dielectric.hpp"
#include "pt/materials/diffuse_light.hpp"
#include "pt/materials/isotropic.hpp"
#include "pt/materials/lambertian.hpp"
#include "pt/materials/material.hpp"
#include "pt/materials/material_ref.hpp"
#include "pt/materials/metal.hpp"
#include "pt/math/color.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include "pt/textures/texture_store.hpp"
#include "pt/util/unreachable.hpp"
#include <cassert>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace pt {

class Sampler;

// Owns every material of a scene, each kind in an array of its own, and reaches one through
// its ref with a switch on the kind: the call lands on a concrete type the compiler can inline.
// Refs stay valid as the arrays grow; pointers into them would not.
class MaterialStore {
public:
    // Each appends to its kind's array and returns a ref to the new entry; the index counts within the kind.
    [[nodiscard]] MaterialRef add(const Lambertian& material);
    [[nodiscard]] MaterialRef add(const Metal& material);
    [[nodiscard]] MaterialRef add(const Dielectric& material);
    [[nodiscard]] MaterialRef add(const DiffuseLight& material);
    [[nodiscard]] MaterialRef add(const Isotropic& material);

    // Calls f with the material ref names, as its own type. Every kind is a case and there is no
    // default, so a kind added to the enum and missed here is a compiler warning.
    template <typename F>
    [[nodiscard]] decltype(auto) visit(MaterialRef ref, F&& f) const;

    // A kind that does not emit, or carries no density, does not say so: the answers below are the ones it would give.
    [[nodiscard]] Color emitted(MaterialRef ref, const Vec3& incoming, const HitRecord& rec) const;

    [[nodiscard]] std::optional<ScatterRecord> scatter(MaterialRef ref, const Vec3& incoming, const HitRecord& rec, Sampler& sampler) const;

    [[nodiscard]] Float scattering_pdf(MaterialRef ref, const Vec3& incoming, const HitRecord& rec, const Vec3& scattered) const;

    // The textures the materials look up; owned here because no material is evaluated without them.
    [[nodiscard]] TextureStore& textures() noexcept { return textures_; }
    [[nodiscard]] const TextureStore& textures() const noexcept { return textures_; }

private:
    TextureStore textures_;
    std::vector<Lambertian> lambertians_;
    std::vector<Metal> metals_;
    std::vector<Dielectric> dielectrics_;
    std::vector<DiffuseLight> diffuse_lights_;
    std::vector<Isotropic> isotropics_;
};

template <typename F>
decltype(auto) MaterialStore::visit(MaterialRef ref, F&& f) const {
    switch (ref.kind()) {
    case MaterialKind::lambertian:
        assert(ref.index() < lambertians_.size());
        return std::invoke(std::forward<F>(f), lambertians_[ref.index()]);
    case MaterialKind::metal:
        assert(ref.index() < metals_.size());
        return std::invoke(std::forward<F>(f), metals_[ref.index()]);
    case MaterialKind::dielectric:
        assert(ref.index() < dielectrics_.size());
        return std::invoke(std::forward<F>(f), dielectrics_[ref.index()]);
    case MaterialKind::diffuse_light:
        assert(ref.index() < diffuse_lights_.size());
        return std::invoke(std::forward<F>(f), diffuse_lights_[ref.index()]);
    case MaterialKind::isotropic:
        assert(ref.index() < isotropics_.size());
        return std::invoke(std::forward<F>(f), isotropics_[ref.index()]);
    }

    unreachable();
}

inline Color MaterialStore::emitted(MaterialRef ref, const Vec3& incoming, const HitRecord& rec) const {
    return visit(ref, [&](const auto& material) -> Color {
        if constexpr (requires { material.emitted(incoming, rec, textures_); })
            return material.emitted(incoming, rec, textures_);
        else
            return Color(0.0_f, 0.0_f, 0.0_f);
    });
}

inline std::optional<ScatterRecord> MaterialStore::scatter(MaterialRef ref, const Vec3& incoming, const HitRecord& rec, Sampler& sampler) const {
    return visit(ref, [&](const auto& material) -> std::optional<ScatterRecord> {
        return material.scatter(incoming, rec, textures_, sampler);
    });
}

inline Float MaterialStore::scattering_pdf(MaterialRef ref, const Vec3& incoming, const HitRecord& rec, const Vec3& scattered) const {
    return visit(ref, [&](const auto& material) -> Float {
        if constexpr (requires { material.scattering_pdf(incoming, rec, scattered); })
            return material.scattering_pdf(incoming, rec, scattered);
        else
            return 0.0_f;
    });
}

} // namespace pt
