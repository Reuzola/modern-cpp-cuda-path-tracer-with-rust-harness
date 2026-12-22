#pragma once
#include "pt/math/interval.hpp"
#include "pt/math/ray.hpp"
#include "pt/util/isa.hpp"

namespace pt {

class TopLevelBvh;
struct SurfaceHit;

// The queries a world answers, as one instruction set's build of them. Chosen per query rather than per node: a
// call at every node would cost more than a faster node test saves, and no compiler inlines through a pointer.
struct TraversalKernels {
    using ClosestHit = bool (*)(const TopLevelBvh& world, const Ray& r, const Interval& ray_t, SurfaceHit& out) noexcept;

    // The instruction set these were compiled for, so that a report can name what ran rather than what was asked for.
    Isa isa;

    // The nearest hit inside ray_t across both levels, written into out; false on a miss, which leaves out untouched.
    ClosestHit closest_hit;
};

// Compiled for whatever the binary was: every machine it starts on can run these.
extern const TraversalKernels baseline_traversal_kernels;

// Only for a CPU that supports AVX2; the file that defines them is empty on any other architecture.
#if defined(__x86_64__)
extern const TraversalKernels avx2_traversal_kernels;
#endif

// The kernels built for `isa`, which this CPU must support.
[[nodiscard]] const TraversalKernels& traversal_kernels(Isa isa) noexcept;

} // namespace pt
