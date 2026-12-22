#pragma once
#include "pt/math/interval.hpp"
#include "pt/math/ray.hpp"

namespace pt {

class TopLevelBvh;
struct SurfaceHit;

// The queries a world answers, as one instruction set's build of them. Chosen per query rather than per node: a
// call at every node would cost more than a faster node test saves, and no compiler inlines through a pointer.
struct TraversalKernels {
    using ClosestHit = bool (*)(const TopLevelBvh& world, const Ray& r, const Interval& ray_t, SurfaceHit& out) noexcept;

    // The nearest hit inside ray_t across both levels, written into out; false on a miss, which leaves out untouched.
    ClosestHit closest_hit;
};

// Compiled for whatever the binary was: every machine it starts on can run these.
extern const TraversalKernels baseline_traversal_kernels;

} // namespace pt
