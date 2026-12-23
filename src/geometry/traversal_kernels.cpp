#include "pt/geometry/traversal_kernels.hpp"
#include "pt/geometry/closest_hit.hpp"
#include "pt/geometry/node_kernels.hpp"
#include "pt/geometry/top_level_bvh.hpp"
#include "pt/geometry/wide_bvh.hpp"
#include "pt/math/interval.hpp"
#include "pt/math/ray.hpp"
#include "pt/util/isa.hpp"
#include "pt/util/unreachable.hpp"
#include <cassert>

namespace pt {

namespace {

struct BaselineKernels : ScalarKernels {
    using ChildTest = VectorChildTest<bvh_width>;
};

bool closest_hit_baseline(const TopLevelBvh& world, const Ray& r, const Interval& ray_t, SurfaceHit& out) noexcept {
    return closest_hit<BaselineKernels>(world, r, ray_t, out);
}

} // namespace

constinit const TraversalKernels baseline_traversal_kernels{.isa = Isa::baseline, .closest_hit = closest_hit_baseline};

const TraversalKernels& traversal_kernels(Isa isa) noexcept {
    assert(cpu_supports(isa));
    switch (isa) {
    case Isa::baseline: return baseline_traversal_kernels;
    case Isa::avx2:
#if defined(__x86_64__)
        return avx2_traversal_kernels;
#else
        break;
#endif
    }
    unreachable();
}

} // namespace pt
