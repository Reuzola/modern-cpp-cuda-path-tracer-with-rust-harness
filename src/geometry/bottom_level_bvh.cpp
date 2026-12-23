#include "pt/geometry/bottom_level_bvh.hpp"
#include "pt/geometry/bvh.hpp"
#include "pt/geometry/level.hpp"
#include "pt/geometry/primitive_store.hpp"
#include "pt/geometry/wide_bvh.hpp"
#include "pt/math/aabb.hpp"
#include <cassert>
#include <span>
#include <utility>

namespace pt {

BottomLevelBvh::BottomLevelBvh(std::span<const LevelItem> items, const BvhBuildSettings& settings) {
    LevelBuild build = build_level(items, {}, settings);
    assert(build.instances.empty());

    topology_ = std::move(build.topology);
    store_ = std::move(build.store);
}

Aabb BottomLevelBvh::bounding_box() const noexcept { return topology_.bounding_box(); }

} // namespace pt
