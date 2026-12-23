#pragma once
#include "pt/math/scalar.hpp" // IWYU pragma: keep
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace pt {

// N Floats in one vector register, or in as many as the target needs. Arithmetic and comparisons act lane by lane, and
// `a > b ? a : b` picks per lane with exactly its scalar meaning, NaN included. Never passed or returned by value: how
// a 256-bit vector travels between functions depends on the instruction set each of them was compiled for.
template <std::size_t N>
using FloatLanes = Float __attribute__((ext_vector_type(N)));

// What comparing two FloatLanes gives: an integer per lane, every bit set where the comparison holds and none where not.
template <std::size_t N>
using LaneMask = decltype(FloatLanes<N>{} < FloatLanes<N>{});

// Bit k is set when lane k of the mask is. Always inlined, so it is compiled for the instruction set of its caller.
template <std::size_t N>
    requires(N == 2 || N == 4 || N == 8)
[[nodiscard]] [[gnu::always_inline]] inline std::uint32_t lane_bits(const LaneMask<N>& mask) noexcept {
    using Bits = bool __attribute__((ext_vector_type(N)));
    const Bits packed = __builtin_convertvector(mask, Bits);
    static_assert(sizeof(packed) == 1);

    std::uint8_t bits = 0;
    std::memcpy(&bits, &packed, sizeof(bits));
    // Below eight lanes the byte's upper bits are padding.
    return bits & ((std::uint32_t{1} << N) - 1U);
}

} // namespace pt
