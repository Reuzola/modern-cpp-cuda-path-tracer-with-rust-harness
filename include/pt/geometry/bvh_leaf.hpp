#pragma once
#include "pt/geometry/primitive_kind.hpp"
#include <cstdint>
#include <type_traits>

namespace pt {

// What a leaf names: a run of one kind's primitives, by where it starts in that kind's arrays and how long it is.
// A value, not a place in a tree: whichever node format holds a leaf hands it over as one, so the stores that
// test it know nothing about nodes.
struct BvhLeaf {
    std::uint32_t offset; // First slot: in the build's order as built, in its kind's arrays once laid out
    std::uint16_t count;  // Slots in the run; never zero for a leaf a tree hands over
    PrimitiveKind kind;   // Whose arrays offset indexes

    friend constexpr bool operator==(const BvhLeaf&, const BvhLeaf&) noexcept = default;
};

// Eight bytes, no pointer, nothing to construct: a node format can carry it as it is, a device buffer can hold it,
// and an array of them costs nothing to declare. Always made whole, by designated initializers.
static_assert(sizeof(BvhLeaf) == 8);
static_assert(std::is_trivial_v<BvhLeaf>);

} // namespace pt
