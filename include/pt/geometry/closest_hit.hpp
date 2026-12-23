#pragma once
#include "pt/geometry/bottom_level_bvh.hpp"
#include "pt/geometry/bvh_leaf.hpp"
#include "pt/geometry/instance.hpp"
#include "pt/geometry/primitive_kind.hpp"
#include "pt/geometry/primitive_store.hpp"
#include "pt/geometry/top_level_bvh.hpp"
#include "pt/geometry/wide_bvh.hpp"
#include "pt/math/interval.hpp"
#include "pt/math/ray.hpp"
#include "pt/math/scalar.hpp"
#include "pt/util/stats.hpp"
#include <concepts>
#include <cstdint>
#include <optional>
#include <type_traits>

// The closest-hit query as source to be compiled once per instruction set. Only the files that define a set of traversal
// kernels, and the tests that hold them to the scalar reference, should need this header; everyone else asks the world.

namespace pt {

// What one instruction set brings to the query: its node test and its leaf test. Each file that compiles the
// query names a type of its own, in an unnamed namespace, so no two builds of it can be merged by the linker.
template <typename K>
concept QueryKernels = BvhChildTest<typename K::ChildTest, bvh_width> &&
                       requires(const PrimitiveStore& store, BvhLeaf leaf, const Ray& r, const Interval& open, PrimitiveHit& hit) {
                           { K::closest_in_leaf(store, leaf, r, open, hit) } noexcept -> std::same_as<std::optional<Float>>;
                       };

// The reference every other set must match bit for bit, and the base one derives from to replace a kernel at a time.
struct ScalarKernels {
    using ChildTest = ScalarChildTest<bvh_width>;

    [[nodiscard]] static std::optional<Float> closest_in_leaf(const PrimitiveStore& store, BvhLeaf leaf, const Ray& r,
                                                              const Interval& open, PrimitiveHit& hit) noexcept {
        return store.closest_in_leaf(leaf, r, open, hit);
    }
};

static_assert(QueryKernels<ScalarKernels>);

// The nearest candidate in one bottom-level tree, written into hit; its distance, or nothing on a miss.
template <QueryKernels Kernels>
[[nodiscard]] std::optional<Float> closest_in_bottom_level(const BottomLevelBvh& tree, const Ray& r, const Interval& ray_t, PrimitiveHit& hit) noexcept {
    // clang-format off
    return bvh_closest_hit(tree.topology(), r, ray_t, [&tree, &r, &hit](BvhLeaf leaf, const Interval& open) {
        return Kernels::closest_in_leaf(tree.store(), leaf, r, open, hit);
    },
    std::type_identity<typename Kernels::ChildTest>{});
    // clang-format on
}

// The whole query, both levels: what TopLevelBvh::intersect answers.
template <QueryKernels Kernels>
[[nodiscard]] bool closest_hit(const TopLevelBvh& world, const Ray& r, const Interval& ray_t, SurfaceHit& out) noexcept {
    // The caller's report is the one candidate state for both levels. Every report is nearer than all before it,
    // wherever it came from, so the kind of the latest report and the instance it came through name the winner
    // together. Written only by reports, which is what leaves `out` untouched on a miss.
    const std::optional<Float> found = bvh_closest_hit(
        world.topology(), r, ray_t, [&](BvhLeaf leaf, const Interval& open) -> std::optional<Float> {
            if (is_primitive_kind(leaf.kind)) {
                const std::optional<Float> t = Kernels::closest_in_leaf(world.store(), leaf, r, open, out.primitive);
                if (t) out.instance = SurfaceHit::no_instance;
                return t;
            }

            // An instance run, narrowing as it goes like any other leaf.
            Float closest = open.max;
            bool leaf_hit{false};

            const std::uint32_t end = leaf.offset + static_cast<std::uint32_t>(leaf.count);
            for (std::uint32_t slot = leaf.offset; slot < end; ++slot) {
                count_instance_entry();

                const Instance& instance = world.instances()[slot];
                const Ray local = instance.to_local(r);
                const std::optional<Float> t = closest_in_bottom_level<Kernels>(world.bottom_levels()[instance.bvh()], local, Interval(open.min, closest), out.primitive);
                if (t) {
                    closest = *t;
                    out.instance = slot;
                    leaf_hit = true;
                }
            }

            return leaf_hit ? std::optional<Float>(closest) : std::nullopt;
        },
        std::type_identity<typename Kernels::ChildTest>{});

    return found.has_value();
}

} // namespace pt
