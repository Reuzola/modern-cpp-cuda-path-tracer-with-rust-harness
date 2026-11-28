#pragma once
#include <compare>
#include <cstdint>
#include <type_traits>

namespace pt {

// Every kind of material the engine shades. Closed on purpose: a kind is a switch
// case, here and in a device kernel, never a slot in a vtable.
enum class MaterialKind : std::uint8_t {
    lambertian,
    metal,
    dielectric,
    diffuse_light,
    isotropic,
};

// Names one material of a store: which kind's array, and where in it. Plain data, so
// a primitive array or a device buffer holds it as it is. Carries what a fill must know
// before any shading - whether uv will be read - so geometry never reaches into the store.
struct MaterialRef {
    std::uint32_t index{};
    MaterialKind kind{};

    // Fixed when the material is added. A ref made without a store says yes: a wrong
    // yes costs a fill its coordinates, a wrong no the image.
    bool reads_uv = true;

    // NOLINTNEXTLINE(readability-implicit-bool-conversion): the defaulted <=> promotes the bool member.
    friend constexpr std::strong_ordering operator<=>(const MaterialRef&, const MaterialRef&) noexcept = default;
};

static_assert(std::is_trivially_copyable_v<MaterialRef>);

static_assert(sizeof(MaterialRef) == 8); // The footprint of the pointer it replaces.

} // namespace pt
