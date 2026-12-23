#include "pt/math/scalar.hpp"
#include "pt/math/simd.hpp"
#include <array>
#include <catch2/catch_message.hpp>
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

using pt::Float;
using pt::operator""_f;

using Lanes2 = std::integral_constant<std::size_t, 2>;
using Lanes4 = std::integral_constant<std::size_t, 4>;
using Lanes8 = std::integral_constant<std::size_t, 8>;

TEMPLATE_TEST_CASE("bit k of a mask is lane k's answer, and no other bit is set", "[math][simd]", Lanes2, Lanes4, Lanes8) {
    constexpr std::size_t lanes = TestType::value;

    // Every mask there is: few enough to try them all.
    for (std::uint32_t expected = 0; expected < (std::uint32_t{1} << lanes); ++expected) {
        std::array<Float, lanes> values{};
        for (std::size_t lane = 0; lane < lanes; ++lane)
            values[lane] = ((expected >> lane) & 1U) != 0 ? 1.0_f : -1.0_f;

        pt::FloatLanes<lanes> loaded{};
        std::memcpy(&loaded, values.data(), sizeof(loaded));

        CAPTURE(expected);
        REQUIRE(pt::lane_bits<lanes>(loaded > 0.0_f) == expected);
    }
}
