#if defined(__x86_64__)
#include "pt/geometry/box_kernels.hpp"
#include "pt/geometry/box_packet.hpp"
#include "pt/geometry/closest_hit.hpp"
#include "pt/geometry/top_level_bvh.hpp"
#include "pt/geometry/traversal_kernels.hpp"
#include "pt/geometry/wide_bvh.hpp"
#include "pt/math/interval.hpp"
#include "pt/math/ray.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include "pt/util/isa.hpp"
#include <array>
#include <cstdint>

namespace pt {

// AVX2 is opened for the functions below, never for the file: a compiler flag would also apply to every inline
// function the headers above share with the rest of the program, and the linker may keep this file's copy of one
// for everybody, which kills the program on a CPU without AVX2 even when the baseline kernels were chosen.
// Nothing may be included past this line, and the feature list must match what cpu_supports() asks for. FMA stays
// out: it rounds once where the baseline rounds twice, and the two would stop agreeing.
#pragma clang attribute push(__attribute__((target("avx2"))), apply_to = function)

namespace {

// The shared node test, compiled here. A template from a header is not covered by the pragma: it turns into AVX2 only
// where it is inlined into a function that is, which a build without optimization never does. This class is defined
// inside the region, so it is AVX2 at every optimization level.
class Avx2BoxTest {
public:
    Avx2BoxTest(const Point3& origin, const Vec3& inv_dir) noexcept : test_(origin, inv_dir) {}

    [[nodiscard]] std::uint32_t operator()(const BoxPacket<bvh_width>& boxes, const Interval& ray_t,
                                           std::array<Float, bvh_width>& t_enter) const noexcept {
        return test_(boxes, ray_t, t_enter);
    }

private:
    VectorBoxTest<bvh_width> test_;
};

struct Avx2Kernels : ScalarKernels {
    using BoxTest = Avx2BoxTest;
};

bool closest_hit_avx2(const TopLevelBvh& world, const Ray& r, const Interval& ray_t, SurfaceHit& out) noexcept {
    return closest_hit<Avx2Kernels>(world, r, ray_t, out);
}

} // namespace

#pragma clang attribute pop

constinit const TraversalKernels avx2_traversal_kernels{.isa = Isa::avx2, .closest_hit = closest_hit_avx2};

} // namespace pt

#endif
