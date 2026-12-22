#if defined(__x86_64__)

#include "pt/geometry/closest_hit.hpp"
#include "pt/geometry/top_level_bvh.hpp"
#include "pt/geometry/traversal_kernels.hpp"
#include "pt/math/interval.hpp"
#include "pt/math/ray.hpp"
#include "pt/util/isa.hpp"

namespace pt {

// AVX2 is opened for the functions below, never for the file: a compiler flag would also apply to every inline
// function the headers above share with the rest of the program, and the linker may keep this file's copy of one
// for everybody, which kills the program on a CPU without AVX2 even when the baseline kernels were chosen.
// Nothing may be included past this line, and the feature list must match what cpu_supports() asks for. FMA stays
// out: it rounds once where the baseline rounds twice, and the two would stop agreeing.
#pragma clang attribute push(__attribute__((target("avx2"))), apply_to = function)

namespace {

struct Avx2Kernels : ScalarKernels {};

bool closest_hit_avx2(const TopLevelBvh& world, const Ray& r, const Interval& ray_t, SurfaceHit& out) noexcept {
    return closest_hit<Avx2Kernels>(world, r, ray_t, out);
}

} // namespace

#pragma clang attribute pop

constinit const TraversalKernels avx2_traversal_kernels{.isa = Isa::avx2, .closest_hit = closest_hit_avx2};

} // namespace pt

#endif
