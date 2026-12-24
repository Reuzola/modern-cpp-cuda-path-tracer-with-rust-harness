#include "pt/geometry/box_kernels.hpp"
#include "pt/geometry/box_packet.hpp"
#include "pt/geometry/primitive_kind.hpp"
#include "pt/geometry/wide_bvh.hpp"
#include "pt/math/aabb.hpp"
#include "pt/math/constants.hpp"
#include "pt/math/interval.hpp"
#include "pt/math/ray.hpp"
#include "pt/math/sampler.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include "pt/util/isa.hpp"
#include "support/box_rays.hpp"
#include <array>
#include <bit>
#include <catch2/catch_message.hpp>
#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <type_traits>
#include <vector>

namespace {

using pt::Aabb;
using pt::Float;
using pt::Interval;
using pt::Point3;
using pt::Ray;
using pt::Sampler;
using pt::Vec3;
using pt::operator""_f;

using Width2 = std::integral_constant<std::size_t, 2>;
using Width4 = std::integral_constant<std::size_t, 4>;
using Width8 = std::integral_constant<std::size_t, 8>;

const Interval visible{0.0_f, pt::infinity};

#if defined(__x86_64__)
// The same source compiled for AVX2, at every width: the engine compiles it so at its own width only.
template <std::size_t Width>
class Avx2BoxTest {
public:
    __attribute__((target("avx2"))) Avx2BoxTest(const Point3& origin, const Vec3& inv_dir) noexcept : test_(origin, inv_dir) {}

    [[nodiscard]] __attribute__((target("avx2"))) std::uint32_t operator()(const pt::BoxPacket<Width>& boxes, const Interval& ray_t,
                                                                           std::array<Float, Width>& t_enter) const noexcept {
        return test_(boxes, ray_t, t_enter);
    }

private:
    pt::VectorBoxTest<Width> test_;
};
#endif

// Bits, not values: `==` would accept a zero of the other sign.
[[nodiscard]] bool same_bits(Float a, Float b) {
    using Bytes = std::array<std::byte, sizeof(Float)>;
    return std::bit_cast<Bytes>(a) == std::bit_cast<Bytes>(b);
}

// Whether `Test` answers every slot as Aabb::intersect answers its box: the same slots, at the same distances.
template <typename Test, std::size_t Width>
[[nodiscard]] bool agrees_with_boxes(const pt::WideBvhNode<Width>& node, const Ray& r, const Interval& ray_t) {
    const Vec3 inv_dir = pt_test::reciprocal(r.direction());
    std::array<Float, Width> t_enter{};
    const std::uint32_t hits = Test(r.origin(), inv_dir)(node.boxes, ray_t, t_enter);

    if (hits >= (std::uint32_t{1} << Width)) return false;
    for (std::size_t slot = 0; slot < Width; ++slot) {
        const std::optional<Float> expected = node.child_bounds(slot).intersect(r.origin(), inv_dir, ray_t);
        if (((hits >> slot) & 1U) != (expected ? 1U : 0U)) return false;
        if (expected && !same_bits(t_enter[slot], *expected)) return false;
    }
    return true;
}

template <std::size_t Width>
void require_every_build_agrees(const pt::WideBvhNode<Width>& node, const Ray& r, const Interval& ray_t) {
    REQUIRE(agrees_with_boxes<pt::VectorBoxTest<Width>>(node, r, ray_t));
#if defined(__x86_64__)
    if (pt::cpu_supports(pt::Isa::avx2)) REQUIRE(agrees_with_boxes<Avx2BoxTest<Width>>(node, r, ray_t));
#endif
}

[[nodiscard]] pt::BvhChild any_leaf() {
    return pt::BvhChild::from_leaf({.offset = 0, .count = 1, .kind = pt::PrimitiveKind::sphere});
}

} // namespace

TEMPLATE_TEST_CASE("a vector node test answers every slot exactly as its box would", "[geometry][simd]", Width2, Width4, Width8) {
    constexpr std::size_t width = TestType::value;
    const std::vector<Aabb> boxes = pt_test::random_boxes(64, 577);
    const Aabb bounds = pt_test::union_of(boxes);
    Sampler sampler{pt::sampler_seed(47, 0, 0)};

    for (std::size_t i = 0; i < 2'000; ++i) {
        // From one slot to all of them, so empty slots sit beside valid ones at every fill.
        pt::WideBvhNode<width> node;
        const std::size_t filled = 1 + i % width;
        for (std::size_t slot = 0; slot < filled; ++slot)
            node.set_child(slot, boxes[(i * width + slot) % boxes.size()], any_leaf());

        CAPTURE(i);
        require_every_build_agrees(node, pt_test::ray_into_scene(sampler, bounds), visible);
        require_every_build_agrees(node, pt_test::ray_inside_scene(sampler, bounds), visible);
        const Ray short_ray = pt_test::ray_into_scene(sampler, bounds);
        require_every_build_agrees(node, short_ray, Interval(0.001_f, sampler.next_scalar(1.0_f, 30.0_f)));
    }
}

TEMPLATE_TEST_CASE("a vector node test agrees on zeros, infinities and NaN", "[geometry][simd]", Width2, Width4, Width8) {
    constexpr std::size_t width = TestType::value;
    constexpr Float nan = std::numeric_limits<Float>::quiet_NaN();

    // Few enough values that an origin often lands exactly on a face, and 0 * inf is met on every axis.
    constexpr std::array corners{0.0_f, -0.0_f, 1.0_f, -1.0_f, 0.5_f, -3.0_f, 1e-30_f, -1e30_f};
    constexpr std::array components{0.0_f, -0.0_f, 1.0_f, -1.0_f, 0.5_f, -3.0_f, 1e-30_f, -1e30_f, pt::infinity, -pt::infinity, nan};

    Sampler sampler{pt::sampler_seed(53, 0, 0)};
    const auto pick = [&sampler](const auto& values) {
        const Float x = values[sampler.next_below(static_cast<std::uint32_t>(values.size()))];
        const Float y = values[sampler.next_below(static_cast<std::uint32_t>(values.size()))];
        const Float z = values[sampler.next_below(static_cast<std::uint32_t>(values.size()))];
        return Vec3(x, y, z);
    };

    for (std::size_t i = 0; i < 20'000; ++i) {
        pt::WideBvhNode<width> node;
        const std::size_t filled = 1 + i % width;
        for (std::size_t slot = 0; slot < filled; ++slot) {
            const Point3 a = pick(corners);
            const Point3 b = pick(corners);
            node.set_child(slot, Aabb(a, b), any_leaf());
        }

        const Point3 origin = pick(components);
        const Vec3 direction = pick(components);
        CAPTURE(i);
        require_every_build_agrees(node, Ray(origin, direction), i % 2 == 0 ? visible : Interval(0.0_f, 3.0_f));
    }
}

TEMPLATE_TEST_CASE("a vector node test agrees on rays that graze a corner", "[geometry][simd]", Width2, Width4, Width8) {
    constexpr std::size_t width = TestType::value;
    const std::vector<Aabb> boxes = pt_test::random_boxes(64, 577);
    const Aabb bounds = pt_test::union_of(boxes);
    Sampler sampler{pt::sampler_seed(59, 0, 0)};

    for (std::size_t i = 0; i < 5'000; ++i) {
        pt::WideBvhNode<width> node;
        for (std::size_t slot = 0; slot < width; ++slot)
            node.set_child(slot, boxes[(i * width + slot) % boxes.size()], any_leaf());

        // A ray through a corner may enter and leave the box at one distance, up to rounding: whether the box is
        // kept is then decided by the widened exit alone, which no ray through a box's interior ever asks about.
        const Aabb box = node.child_bounds(i % width);
        const std::uint32_t corner = sampler.next_below(8);
        const Point3 target((corner & 1U) != 0 ? box.x.max : box.x.min, (corner & 2U) != 0 ? box.y.max : box.y.min,
                            (corner & 4U) != 0 ? box.z.max : box.z.min);
        const Point3 origin = pt_test::ray_into_scene(sampler, bounds).origin();

        CAPTURE(i, corner);
        require_every_build_agrees(node, Ray(origin, target - origin), visible);
    }
}
