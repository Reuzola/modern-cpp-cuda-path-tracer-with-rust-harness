#include "pt/geometry/top_level_bvh.hpp"
#include "pt/geometry/bottom_level_bvh.hpp"
#include "pt/geometry/bvh.hpp"
#include "pt/geometry/bvh_node.hpp"
#include "pt/geometry/instance.hpp"
#include "pt/geometry/level.hpp"
#include "pt/geometry/primitive_kind.hpp"
#include "pt/geometry/primitive_store.hpp"
#include "pt/math/aabb.hpp"
#include "pt/math/constants.hpp"
#include "pt/math/interval.hpp"
#include "pt/math/ray.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include "pt/util/stats.hpp"
#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace pt {

TopLevelBvh::TopLevelBvh(std::span<const LevelItem> items, std::vector<BottomLevelBvh> bottom_levels, const BvhBuildSettings& settings)
    : bottom_levels_(std::move(bottom_levels)) {
    std::vector<Aabb> bounds;
    bounds.reserve(bottom_levels_.size());
    for (const BottomLevelBvh& level : bottom_levels_) {
        bounds.push_back(level.bounding_box());
    }

    LevelBuild build = build_level(items, bounds, settings);
    topology_ = std::move(build.topology);
    store_ = std::move(build.store);
    instances_ = std::move(build.instances);

    // Decided once rather than per query: whether a scan can stand in for the traversal never changes.
    if (topology_.nodes.size() == 1) {
        if (is_primitive_kind(topology_.nodes[0].kind)) {
            scannable_ = true;
        } else {
            scannable_ = std::ranges::all_of(instances_, [this](const Instance& instance) {
                return bottom_levels_[instance.bvh()].is_single_leaf();
            });
        }
    }
}

bool TopLevelBvh::intersect(const Ray& r, const Interval& ray_t, SurfaceHit& out) const noexcept {
    // The caller's report is the one candidate state for both levels. Every report is nearer than all before it,
    // wherever it came from, so the kind of the latest report and the instance it came through name the winner
    // together. Written only by reports, which is what leaves `out` untouched on a miss.
    const std::optional<Float> found = bvh_closest_hit(
        topology_, r, ray_t, [&](const BvhNode& leaf, const Interval& open) -> std::optional<Float> {
            if (is_primitive_kind(leaf.kind)) {
                const std::optional<Float> t = store_.closest_in_leaf(leaf, r, open, out.primitive);
                if (t) out.instance = SurfaceHit::no_instance;
                return t;
            }

            // An instance run, narrowing as it goes like any other leaf.
            Float closest = open.max;
            bool leaf_hit{false};

            const std::uint32_t end = leaf.offset + static_cast<std::uint32_t>(leaf.count);
            for (std::uint32_t slot = leaf.offset; slot < end; ++slot) {
                count_leaf_test();

                const Instance& instance = instances_[slot];
                const Ray local = instance.to_local(r);
                const std::optional<Float> t = bottom_levels_[instance.bvh()].closest(local, Interval(open.min, closest), out.primitive);
                if (t) {
                    closest = *t;
                    out.instance = slot;
                    leaf_hit = true;
                }
            }

            return leaf_hit ? std::optional<Float>(closest) : std::nullopt;
        });

    return found.has_value();
}

LineCrossings TopLevelBvh::crossings(const Ray& r) const noexcept {
    LineCrossings found;
    if (topology_.nodes.empty()) return found;
    if (!scannable_) return crossings_by_query(r);

    const BvhNode& root = topology_.nodes[0];
    const Vec3 inv_dir(1.0_f / r.direction().x(), 1.0_f / r.direction().y(), 1.0_f / r.direction().z());

    // One box test first: a line that meets the box nowhere ahead of the origin has no crossing ahead, and
    // what lies behind is then never asked for.
    count_node_test();
    if (!root.bbox.intersect(r.origin(), inv_dir, Interval(0.0_f, infinity))) return found;

    if (is_primitive_kind(root.kind)) {
        store_.crossings_in_leaf(root, r, found);
        return found;
    }

    // Each instance moves the ray into its tree's space, where t means the same distance, so its crossings fold in as they are.
    const std::uint32_t end = root.offset + static_cast<std::uint32_t>(root.count);
    for (std::uint32_t slot = root.offset; slot < end; ++slot) {
        count_leaf_test();
        const Instance& instance = instances_[slot];
        bottom_levels_[instance.bvh()].scan_crossings(instance.to_local(r), found);
    }

    return found;
}

LineCrossings TopLevelBvh::crossings_by_query(const Ray& r) const noexcept {
    LineCrossings found;

    // Asked for distances only: nothing found here is ever shaded, so no record is filled.
    SurfaceHit first;
    if (!intersect(r, Interval(0.0_f, infinity), first)) {
        // Nothing ahead: what this tree holds is behind the origin or off the line.
        return found;
    }
    found.ahead = first.t();

    // Asked of the reversed ray rather than with an interval that reaches behind the origin, which the
    // node test does not bound conservatively. Something behind settles the span, so past_ahead is not looked for.
    SurfaceHit behind;
    if (intersect(Ray(r.origin(), -r.direction(), r.time()), Interval(0.0_f, infinity), behind)) {
        found.behind = true;
        return found;
    }

    // Open intervals naturally reject the entry hit at its own distance without nudging. This avoids
    // fixed t-offsets, whose actual world-space distance varies with the ray direction's length.
    SurfaceHit second;
    if (intersect(r, Interval(first.t(), infinity), second)) found.past_ahead = second.t();
    return found;
}

Aabb TopLevelBvh::bounding_box() const noexcept { return topology_.nodes.empty() ? Aabb() : topology_.nodes[0].bbox; }

} // namespace pt
