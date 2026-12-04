#include "pt/scene/scene.hpp"
#include "pt/core/sampleable.hpp"
#include "pt/geometry/media.hpp"
#include "pt/geometry/scene_graph.hpp"
#include "pt/materials/material_ref.hpp"
#include "pt/math/scalar.hpp"
#include <cassert>
#include <span>
#include <utility>

namespace pt {

void Scene::add_object(SceneNode object) {
    assert(!built_);
    roots_.push_back(object);
}

void Scene::add_importance_target(const Sampleable* target) { importance_targets_.add(target); }

LevelPlan Scene::plan() const { return plan_levels(roots_); }

void Scene::build_bvh() {
    assert(!built_);
    world_ = build_levels(plan(), &bvh_stats_);
    media_ = Media(std::move(staged_media_));
    built_ = true;
}

void Scene::add_medium(SceneNode boundary, Float density, MaterialRef phase_function) {
    const std::span<const SceneNode> roots(&boundary, 1);
    staged_media_.emplace_back(build_levels(plan_levels(roots), &bvh_stats_), density, phase_function);
}

} // namespace pt
