#pragma once
#include "pt/core/hittable.hpp"
#include "pt/core/sampleable.hpp"
#include "pt/geometry/bvh.hpp"
#include "pt/geometry/media.hpp"
#include "pt/geometry/mesh.hpp"
#include "pt/geometry/scene_graph.hpp"
#include "pt/geometry/top_level_bvh.hpp"
#include "pt/materials/material.hpp"
#include "pt/materials/material_ref.hpp"
#include "pt/materials/material_store.hpp"
#include "pt/math/color.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include "pt/post/tonemap.hpp"
#include "pt/sampling/importance_targets.hpp"
#include "pt/textures/texture.hpp"
#include "pt/textures/texture_ref.hpp"
#include "pt/util/arena.hpp"
#include "pt/util/isa.hpp"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>

namespace pt {

struct CameraSettings {
    Float vfov = 90.0_f;
    Point3 lookfrom = Point3{0, 0, 0};
    Point3 lookat = Point3{0, 0, 0};
    Vec3 vup = Vec3{0, 1, 0};
    Float defocus_angle = 0.0_f;
    Float focus_dist = 10.0_f;
};

struct RenderSettings {
    int image_width = 100;
    int image_height = 100;
    int samples_per_pixel = 10;
    int max_depth = 10;
    ToneMapSettings tone_map{};
    Color background = Color{0, 0, 0};
    std::uint64_t seed = 0;
};

class Scene {
public:
    CameraSettings camera{};
    RenderSettings render{};

    Scene() = default;
    ~Scene() = default;
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;
    Scene(Scene&&) noexcept = default;
    Scene& operator=(Scene&&) noexcept = default;

    // The built world; empty until build_bvh() has run.
    [[nodiscard]] const TopLevelBvh& world() const noexcept { return world_; }

    [[nodiscard]] const ImportanceTargets& importance_targets() const noexcept { return importance_targets_; }

    [[nodiscard]] Arena<Hittable>& object_arena() noexcept { return objects_; }

    // Where groups and transforms are created; the objects they hold come from create_object() and create_mesh().
    [[nodiscard]] SceneGraph& graph() noexcept { return graph_; }

    template <Texture T, typename... Args>
    [[nodiscard]] TextureRef create_texture(Args&&... args) {
        return materials_.textures().add(T(std::forward<Args>(args)...));
    }

    template <Material T, typename... Args>
    [[nodiscard]] MaterialRef create_material(Args&&... args) {
        return materials_.add(T(std::forward<Args>(args)...));
    }

    template <typename T, typename... Args>
    [[nodiscard]] const T* create_object(Args&&... args) {
        return objects_.create<T>(std::forward<Args>(args)...);
    }

    template <typename... Args>
    [[nodiscard]] const Mesh* create_mesh(Args&&... args) {
        auto owned = std::make_unique<Mesh>(std::forward<Args>(args)...);
        const Mesh* ptr = owned.get();

        meshes_.push_back(std::move(owned));
        return ptr;
    }

    [[nodiscard]] std::size_t mesh_count() const noexcept { return meshes_.size(); }

    // Staged: the object joins the world when build_bvh() builds it.
    void add_object(SceneNode object);

    void add_importance_target(const Sampleable* target);

    // Where every staged object will be placed, without building anything: the plan build_bvh() builds.
    [[nodiscard]] LevelPlan plan() const;

    // Builds the world and the media from everything staged: the world's trees with settings, the media's
    // boundaries with what boundary_build_settings() makes of them, all queried with isa's kernels.
    // Once only: anything staged afterwards would join nothing.
    void build_bvh(const BvhBuildSettings& settings = {}, Isa isa = best_isa());

    // Staged like an object: the boundary is flattened into a tree of its own
    // when build_bvh() runs, and never joins the world.
    void add_medium(SceneNode boundary, Float density, MaterialRef phase_function);

    // Empty until build_bvh() has run, like the world.
    [[nodiscard]] const Media& media() const noexcept { return media_; }

    [[nodiscard]] const BvhStats& bvh_stats() const noexcept { return bvh_stats_; }
    [[nodiscard]] BvhStats& bvh_stats() noexcept { return bvh_stats_; }

    // What build_bvh() was given, and built the world with; the defaults until it has run.
    [[nodiscard]] const BvhBuildSettings& bvh_settings() const noexcept { return bvh_settings_; }

    [[nodiscard]] const MaterialStore& materials() const noexcept { return materials_; }

private:
    struct StagedMedium {
        SceneNode boundary;
        Float density{};
        MaterialRef phase_function;
    };

    // Order is critical: C++ destroys members in reverse. Arenas (owners) must outlive lists (non-owners).
    MaterialStore materials_;
    std::vector<std::unique_ptr<Mesh>> meshes_;
    Arena<Hittable> objects_;
    SceneGraph graph_;             // The groups and transforms staged objects are made of
    std::vector<SceneNode> roots_; // Objects waiting for build_bvh()
    TopLevelBvh world_;            // Empty until build_bvh(); reads meshes_ and the materials, never objects_
    bool built_{};
    std::vector<StagedMedium> staged_media_; // Media waiting for build_bvh(), in the order that becomes their ids
    Media media_;                            // Empty until build_bvh()
    ImportanceTargets importance_targets_;
    BvhStats bvh_stats_{};
    BvhBuildSettings bvh_settings_{};
};

static_assert(!std::is_copy_constructible_v<Scene>);
static_assert(std::is_default_constructible_v<Scene>);
static_assert(std::is_nothrow_move_constructible_v<Scene>);

} // namespace pt
