#pragma once
#include "pt/geometry/wide_bvh.hpp"
#include "pt/math/aabb.hpp"
#include "pt/math/interval.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/simd.hpp"
#include "pt/math/vec3.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace pt {

// Aabb::intersect over every slot of a node at once, without a branch. One source for every instruction set: always
// inlined, so it is compiled for whatever its caller is - two 128-bit halves or one 256-bit register at width 8.
template <std::size_t Width>
    requires BvhWidth<Width>
class VectorChildTest {
public:
    [[gnu::always_inline]] VectorChildTest(const Point3& origin, const Vec3& inv_dir) noexcept
        : origin_{origin.x(), origin.y(), origin.z()},
          inv_dir_{inv_dir.x(), inv_dir.y(), inv_dir.z()},
          reversed_{inv_dir.x() < 0, inv_dir.y() < 0, inv_dir.z() < 0} {}

    [[nodiscard]] [[gnu::always_inline]] std::uint32_t operator()(const WideBvhNode<Width>& node, const Interval& ray_t,
                                                                  std::array<Float, Width>& t_enter) const noexcept {
        FloatLanes<Width> enter = ray_t.min;
        FloatLanes<Width> exit = ray_t.max;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            FloatLanes<Width> near{};
            FloatLanes<Width> far{};
            if (reversed_[axis]) {
                std::memcpy(&near, node.upper[axis].data(), sizeof(near));
                std::memcpy(&far, node.lower[axis].data(), sizeof(far));
            } else {
                std::memcpy(&near, node.lower[axis].data(), sizeof(near));
                std::memcpy(&far, node.upper[axis].data(), sizeof(far));
            }

            const FloatLanes<Width> t_near = (near - origin_[axis]) * inv_dir_[axis];
            const FloatLanes<Width> t_far = (far - origin_[axis]) * inv_dir_[axis] * Aabb::exit_widening;

            // The new distance on the left: a NaN fails the comparison, and the bound already held stays.
            enter = t_near > enter ? t_near : enter;
            exit = t_far < exit ? t_far : exit;
        }

        // Written for every slot, hit or not: only the entries of slots hit are ever read.
        std::memcpy(t_enter.data(), &enter, sizeof(enter));
        return lane_bits<Width>(enter <= exit);
    }

private:
    std::array<FloatLanes<Width>, 3> origin_;
    std::array<FloatLanes<Width>, 3> inv_dir_;
    // Whether the ray meets the upper face of each axis first. Compared with zero, not read off the sign bit: the
    // reference swaps on `inv < 0`, which a negative zero and a NaN both fail.
    std::array<bool, 3> reversed_;
};

static_assert(BvhChildTest<VectorChildTest<bvh_width>, bvh_width>);

} // namespace pt
