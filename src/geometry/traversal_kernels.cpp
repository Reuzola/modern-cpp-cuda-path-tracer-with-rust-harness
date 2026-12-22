#include "pt/geometry/traversal_kernels.hpp"
#include "pt/geometry/closest_hit.hpp"
#include "pt/geometry/top_level_bvh.hpp"
#include "pt/math/interval.hpp"
#include "pt/math/ray.hpp"

namespace pt {

namespace {

struct BaselineKernels : ScalarKernels {};

bool closest_hit_baseline(const TopLevelBvh& world, const Ray& r, const Interval& ray_t, SurfaceHit& out) noexcept {
    return closest_hit<BaselineKernels>(world, r, ray_t, out);
}

} // namespace

constinit const TraversalKernels baseline_traversal_kernels{.closest_hit = closest_hit_baseline};

} // namespace pt
