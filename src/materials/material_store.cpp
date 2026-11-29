#include "pt/materials/material_store.hpp"
#include "pt/materials/dielectric.hpp"
#include "pt/materials/diffuse_light.hpp"
#include "pt/materials/isotropic.hpp"
#include "pt/materials/lambertian.hpp"
#include "pt/materials/material_ref.hpp"
#include "pt/materials/metal.hpp"
#include <cassert>
#include <cstdint>

namespace pt {

MaterialRef MaterialStore::add(const Lambertian& material) {
    assert(lambertians_.size() <= MaterialRef::max_index);
    const std::uint32_t index = static_cast<std::uint32_t>(lambertians_.size());
    lambertians_.push_back(material);
    return MaterialRef(MaterialKind::lambertian, index, material.reads_uv());
}

MaterialRef MaterialStore::add(const Metal& material) {
    assert(metals_.size() <= MaterialRef::max_index);
    const std::uint32_t index = static_cast<std::uint32_t>(metals_.size());
    metals_.push_back(material);
    return MaterialRef(MaterialKind::metal, index, material.reads_uv());
}

MaterialRef MaterialStore::add(const Dielectric& material) {
    assert(dielectrics_.size() <= MaterialRef::max_index);
    const std::uint32_t index = static_cast<std::uint32_t>(dielectrics_.size());
    dielectrics_.push_back(material);
    return MaterialRef(MaterialKind::dielectric, index, material.reads_uv());
}

MaterialRef MaterialStore::add(const DiffuseLight& material) {
    assert(diffuse_lights_.size() <= MaterialRef::max_index);
    const std::uint32_t index = static_cast<std::uint32_t>(diffuse_lights_.size());
    diffuse_lights_.push_back(material);
    return MaterialRef(MaterialKind::diffuse_light, index, material.reads_uv());
}

MaterialRef MaterialStore::add(const Isotropic& material) {
    assert(isotropics_.size() <= MaterialRef::max_index);
    const std::uint32_t index = static_cast<std::uint32_t>(isotropics_.size());
    isotropics_.push_back(material);
    return MaterialRef(MaterialKind::isotropic, index, material.reads_uv());
}

} // namespace pt
