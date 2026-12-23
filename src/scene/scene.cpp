#include "pt/scene/scene.hpp"
#include "pt/core/sampleable.hpp"
#include "pt/geometry/bvh.hpp"
#include "pt/geometry/constant_medium.hpp"
#include "pt/geometry/media.hpp"
#include "pt/geometry/scene_graph.hpp"
#include "pt/materials/material_ref.hpp"
#include "pt/math/scalar.hpp"
#include "pt/util/isa.hpp"
#include <cassert>
#include <span>
#include <utility>
#include <vector>

namespace pt {

void Scene::add_object(SceneNode object) {
    assert(!built_);
    roots_.push_back(object);
}

void Scene::add_importance_target(const Sampleable* target) { importance_targets_.add(target); }

LevelPlan Scene::plan() const { return plan_levels(roots_); }

void Scene::build_bvh(const BvhBuildSettings& settings, Isa isa) {
    assert(!built_);
    bvh_settings_ = settings;
    world_ = build_levels(plan(), &bvh_stats_, settings, isa);

    std::vector<ConstantMedium> media;
    const BvhBuildSettings boundary_settings = boundary_build_settings(settings);
    media.reserve(staged_media_.size());
    // After the world, in staging order: a medium's place here is its id.
    for (const StagedMedium& staged : staged_media_) {
        const std::span<const SceneNode> roots(&staged.boundary, 1);
        media.emplace_back(build_levels(plan_levels(roots), &bvh_stats_, boundary_settings, isa), staged.density, staged.phase_function);
    }
    media_ = Media(std::move(media));

    built_ = true;
}

void Scene::add_medium(SceneNode boundary, Float density, MaterialRef phase_function) {
    assert(!built_);
    staged_media_.push_back(StagedMedium{.boundary = boundary, .density = density, .phase_function = phase_function});
}

} // namespace pt
