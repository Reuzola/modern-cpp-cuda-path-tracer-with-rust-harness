#pragma once
#include <cassert>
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

static_assert(static_cast<std::uint32_t>(MaterialKind::isotropic) <= 15, "a kind must fit in the ref's kind bits"); // The last kind.

// Names one material of a store: which kind's array, where in it, and whether its shading reads uv.
// One word rather than three fields: a copy is a single store and a single load, so a ref a fill
// writes and the integrator reads straight back forwards whole from the store buffer. Fields stored
// one by one and loaded as one word stall the load until the stores retire.
class MaterialRef {
    static constexpr int kind_bits = 4;
    static constexpr int reads_uv_shift = 4;
    static constexpr int index_shift = 5;
    static constexpr std::uint32_t kind_mask = (1U << kind_bits) - 1;

    // A ref made without a store names slot 0 of the first kind and says it
    // reads uv: a wrong yes costs a fill its coordinates, a wrong no the image.
    static constexpr std::uint32_t default_bits = 1U << reads_uv_shift;

public:
    static constexpr std::uint32_t max_index = (std::uint32_t{1} << (32 - index_shift)) - 1;

    constexpr MaterialRef() noexcept = default;

    constexpr MaterialRef(MaterialKind kind, std::uint32_t index, bool reads_uv) noexcept {
        assert(index <= max_index);
        bits_ = static_cast<std::uint32_t>(kind) | (reads_uv ? 1U << reads_uv_shift : 0U) | (index << index_shift);
    }

    [[nodiscard]] constexpr std::uint32_t index() const noexcept { return bits_ >> index_shift; }

    [[nodiscard]] constexpr MaterialKind kind() const noexcept { return static_cast<MaterialKind>(bits_ & kind_mask); }

    [[nodiscard]] constexpr bool reads_uv() const noexcept { return ((bits_ >> reads_uv_shift) & 1U) != 0; }

    friend constexpr std::strong_ordering operator<=>(const MaterialRef&, const MaterialRef&) noexcept = default;

private:
    std::uint32_t bits_ = default_bits;
};

static_assert(std::is_trivially_copyable_v<MaterialRef>);
static_assert(sizeof(MaterialRef) == 4); // Half the pointer it replaces.

} // namespace pt
