#pragma once
#include "pt/math/aabb.hpp"
#include "pt/math/constants.hpp"
#include "pt/math/interval.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include <array>
#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace pt {

// Widths a packet of boxes comes in: 4 and 8 are the float lanes of 128- and 256-bit vector registers.
template <std::size_t Width>
concept PacketWidth = Width == 2 || Width == 4 || Width == 8;

namespace detail {

// Every entry of all three axes set to value: the bounds of a node whose slots are all empty.
template <std::size_t Width>
[[nodiscard]] constexpr std::array<std::array<Float, Width>, 3> filled_slabs(Float value) noexcept {
    std::array<Float, Width> row{};
    row.fill(value);
    return {row, row, row};
}

} // namespace detail

// Up to Width boxes, stored per axis and per side, so one vector load reads the same bound of every box. Slots not
// set hold the empty box, which the slab test of a finite ray never accepts - (+inf - o) and (-inf - o) are infinite,
// never the 0 that turns 0 * inf into NaN. A non-finite ray is let into them, so whoever acts on a hit must check that
// its slot holds something.
template <std::size_t Width>
    requires PacketWidth<Width>
struct BoxPacket {
    std::array<std::array<Float, Width>, 3> lower = detail::filled_slabs<Width>(+infinity);
    std::array<std::array<Float, Width>, 3> upper = detail::filled_slabs<Width>(-infinity);

    // One slot's box. Assigned interval by interval: Aabb's interval constructor
    // pads, and a stored box is already padded, so padding it again would move it.
    [[nodiscard]] constexpr Aabb box(std::size_t slot) const noexcept {
        assert(slot < Width);
        Aabb box;
        box.x = Interval(lower[0][slot], upper[0][slot]);
        box.y = Interval(lower[1][slot], upper[1][slot]);
        box.z = Interval(lower[2][slot], upper[2][slot]);
        return box;
    }

    constexpr void set(std::size_t slot, const Aabb& box) noexcept {
        assert(slot < Width);
        for (std::size_t axis = 0; axis < 3; ++axis) {
            lower[axis][slot] = box.axis_interval(static_cast<int>(axis)).min;
            upper[axis][slot] = box.axis_interval(static_cast<int>(axis)).max;
        }
    }
};

// A test of one ray against a packet: built once per query from the ray's origin and reciprocal direction, then asked
// for every packet, so an implementation can prepare the ray once. Bit k of the answer is set when slot k's box is
// hit, and t_enter[k] then holds the distance the ray enters it at; entries of slots missed are unspecified. Every
// implementation agrees with Aabb::intersect on every slot, to the bit, NaN cases included.
template <typename T, std::size_t Width>
concept BoxPacketTest = std::constructible_from<T, const Point3&, const Vec3&> &&
                        requires(const T& test, const BoxPacket<Width>& boxes, const Interval& ray_t, std::array<Float, Width>& t_enter) {
                            { test(boxes, ray_t, t_enter) } noexcept -> std::same_as<std::uint32_t>;
                        };

// The reference every other node test is held to: each slot asks Aabb::intersect itself.
template <std::size_t Width>
    requires PacketWidth<Width>
class ScalarBoxTest {
public:
    ScalarBoxTest(const Point3& origin, const Vec3& inv_dir) noexcept : origin_(origin), inv_dir_(inv_dir) {}

    [[nodiscard]] std::uint32_t operator()(const BoxPacket<Width>& boxes, const Interval& ray_t, std::array<Float, Width>& t_enter) const noexcept {
        std::uint32_t hits = 0;
        for (std::size_t slot = 0; slot < Width; ++slot) {
            const std::optional<Float> t = boxes.box(slot).intersect(origin_, inv_dir_, ray_t);
            if (t) {
                t_enter[slot] = *t;
                hits |= std::uint32_t{1} << slot;
            }
        }
        return hits;
    }

private:
    // By value: a node test never depends on the lifetime of what it was built from.
    Point3 origin_;
    Vec3 inv_dir_;
};

} // namespace pt
