#pragma once
#include <cassert>
#include <compare>
#include <cstdint>
#include <type_traits>

namespace pt {

// Every kind of texture the engine shades. Closed on purpose: a kind is a switch
// case, here and in a device kernel, never a slot in a vtable.
enum class TextureKind : std::uint8_t {
    solid_color,
    checker,
    noise,
    image,
};

static_assert(static_cast<std::uint32_t>(TextureKind::image) <= 15, "a kind must fit in the ref's kind bits"); // The last kind.

// Names one texture of a store: which kind's array, where in it, and whether a lookup through
// it can depend on u and v. One word, for the reason MaterialRef is one: a ref written in one
// place and read in another forwards whole.
class TextureRef {
    static constexpr int kind_bits = 4;
    static constexpr int reads_uv_shift = 4;
    static constexpr int index_shift = 5;
    static constexpr std::uint32_t kind_mask = (1U << kind_bits) - 1;

    // A ref made without a store names slot 0 of the first kind and says it
    // reads uv: a wrong yes costs a fill its coordinates, a wrong no the image.
    static constexpr std::uint32_t default_bits = 1U << reads_uv_shift;

public:
    static constexpr std::uint32_t max_index = (std::uint32_t{1} << (32 - index_shift)) - 1;

    constexpr TextureRef() noexcept = default;

    constexpr TextureRef(TextureKind kind, std::uint32_t index, bool reads_uv) noexcept {
        assert(index <= max_index);
        bits_ = static_cast<std::uint32_t>(kind) | (reads_uv ? 1U << reads_uv_shift : 0U) | (index << index_shift);
    }

    [[nodiscard]] constexpr std::uint32_t index() const noexcept { return bits_ >> index_shift; }

    [[nodiscard]] constexpr TextureKind kind() const noexcept { return static_cast<TextureKind>(bits_ & kind_mask); }

    [[nodiscard]] constexpr bool reads_uv() const noexcept { return ((bits_ >> reads_uv_shift) & 1U) != 0; }

    friend constexpr std::strong_ordering operator<=>(const TextureRef&, const TextureRef&) noexcept = default;

private:
    std::uint32_t bits_ = default_bits;
};

static_assert(std::is_trivially_copyable_v<TextureRef>);
static_assert(sizeof(TextureRef) == 4); // Half the pointer it replaces.

} // namespace pt
