#include "pt/core/hit_record.hpp"
#include "pt/core/hittable.hpp"
#include "pt/geometry/bvh.hpp"
#include "pt/geometry/constant_medium.hpp"
#include "pt/geometry/media.hpp"
#include "pt/geometry/quad.hpp"
#include "pt/geometry/sphere.hpp"
#include "pt/materials/lambertian.hpp"
#include "pt/materials/material_ref.hpp"
#include "pt/math/aabb.hpp"
#include "pt/math/color.hpp"
#include "pt/math/constants.hpp"
#include "pt/math/interval.hpp"
#include "pt/math/ray.hpp"
#include "pt/math/sampler.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include "pt/scene/scene.hpp"
#include "pt/textures/solid_color.hpp"
#include "pt/textures/texture_ref.hpp"
#include "pt/textures/texture_store.hpp"
#include "support/test_support.hpp"
#include <catch2/catch_test_macros.hpp>
#include <optional>
#include <utility>

namespace {

using pt::Aabb;
using pt::Color;
using pt::Float;
using pt::HitRecord;
using pt::Hittable;
using pt::Interval;
using pt::Lambertian;
using pt::MaterialRef;
using pt::Point3;
using pt::Quad;
using pt::Ray;
using pt::Sampler;
using pt::Scene;
using pt::SolidColor;
using pt::Sphere;
using pt::Vec3;
using pt::operator""_f;
using pt_test::make_sampler;
using pt_test::require_color_near;
using pt_test::require_near;

const Interval visible{0.001_f, pt::infinity};
const Ray forward{Point3(0, 0, 0), Vec3(0, 0, 1)};

int live_objects = 0;

/// A hittable that counts its own lifetime, to watch the arena's ownership.
class CountedHittable final : public Hittable {
public:
    CountedHittable() noexcept { ++live_objects; }

    CountedHittable(const CountedHittable&) = delete;
    CountedHittable& operator=(const CountedHittable&) = delete;

    ~CountedHittable() override { --live_objects; }

    [[nodiscard]] bool hit(const Ray&, const Interval&, HitRecord&) const override { return false; }

    [[nodiscard]] Aabb bounding_box() const override { return Aabb(Point3(-1, -1, -1), Point3(1, 1, 1)); }
};

} // namespace

TEST_CASE("a fresh scene is empty in every dimension", "[scene]") {
    const Scene scene;

    HitRecord rec;
    REQUIRE_FALSE(scene.world().hit(forward, visible, rec));
    REQUIRE(scene.importance_targets().empty());
    REQUIRE(scene.media().empty());
    REQUIRE(scene.mesh_count() == 0);

    // Defaults come from the settings structs, so a scene file may leave any of
    // them out and still describe a renderable image.
    REQUIRE(scene.render.image_width > 0);
    REQUIRE(scene.render.samples_per_pixel > 0);
}

TEST_CASE("objects added to a scene reach its world once it is built", "[scene]") {
    Scene scene;

    const pt::TextureRef grey = scene.create_texture<SolidColor>(Color(0.5_f, 0.5_f, 0.5_f));
    const MaterialRef material = scene.create_material<Lambertian>(grey);
    const Sphere* sphere = scene.create_object<Sphere>(Point3(0, 0, 5), 1.0_f, material);

    scene.add_object(sphere);

    // Staged, not yet in any tree: the world is built in one go, the way an
    // accelerator commits the geometry attached to it.
    HitRecord rec;
    REQUIRE_FALSE(scene.world().hit(forward, visible, rec));

    scene.build_bvh();

    REQUIRE(scene.world().hit(forward, visible, rec));
    require_near(rec.t, 4.0_f);

    // The record carries the material through as a ref into the scene's store,
    // so a texture created here is reachable from a hit through the scene alone.
    REQUIRE(rec.mat == material);
}

TEST_CASE("the arenas own what the scene creates", "[scene]") {
    live_objects = 0;

    {
        Scene scene;
        for (int i = 0; i < 4; ++i) {
            static_cast<void>(scene.create_object<CountedHittable>());
        }
        REQUIRE(live_objects == 4);
    }

    // Destroyed exactly once each: the arena owns what the scene creates whether or
    // not anything places it. The world copies the shapes it tests and keeps no
    // pointer into the arena, so nothing it holds can outlive what it reads.
    REQUIRE(live_objects == 0);
}

TEST_CASE("a texture ref keeps naming its texture as the scene grows", "[scene]") {
    Scene scene;

    const pt::TextureRef first = scene.create_texture<SolidColor>(Color(1, 0, 0));

    for (int i = 0; i < 500; ++i) {
        static_cast<void>(scene.create_texture<SolidColor>(Color(0, 1, 0)));
    }

    // The store's arrays reallocate many times over and the textures move with them; a ref is an
    // index, so it still names the same one. Materials hold refs taken at load time, so a loader
    // that creates a texture early and a hundred more afterwards depends on this - a pointer into
    // the array would not survive it.
    const pt::TextureRef last = scene.create_texture<SolidColor>(Color(0, 0, 1));
    REQUIRE(first != last);

    const pt::TextureStore& textures = scene.materials().textures();
    require_color_near(textures.value(first, 0, 0, Point3(0, 0, 0)), Color(1, 0, 0));
    require_color_near(textures.value(last, 0, 0, Point3(0, 0, 0)), Color(0, 0, 1));
}

TEST_CASE("meshes are owned outside the arena and counted", "[scene]") {
    const Scene scene;
    REQUIRE(scene.mesh_count() == 0);
}

TEST_CASE("importance targets are collected separately from the world", "[scene]") {
    Scene scene;

    const pt::TextureRef white = scene.create_texture<SolidColor>(Color(1, 1, 1));
    const MaterialRef material = scene.create_material<Lambertian>(white);
    const Quad* light = scene.create_object<Quad>(Point3(-1, -1, 2), Vec3(2, 0, 0), Vec3(0, 2, 0), material);

    scene.add_object(light);
    scene.add_importance_target(light);

    REQUIRE_FALSE(scene.importance_targets().empty());

    // The same object appears in both: one list is what a ray can hit, the other
    // is what a shading point should aim at. A light that was only in the second
    // would be sampled towards and then not be there.
    Sampler sampler = make_sampler(101);
    const Vec3 direction = scene.importance_targets().sample_direction(Point3(0, 0, 0), sampler);
    REQUIRE(scene.importance_targets().pdf_direction(Point3(0, 0, 0), direction) > 0.0_f);
}

TEST_CASE("media live beside the world, not inside it", "[scene]") {
    Scene scene;

    const pt::TextureRef smoke = scene.create_texture<SolidColor>(Color(0.2_f, 0.2_f, 0.2_f));
    const MaterialRef phase = scene.create_material<Lambertian>(smoke);
    const Sphere* boundary = scene.create_object<Sphere>(Point3(0, 0, 15), 10.0_f, phase);

    scene.add_medium(boundary, 0.5_f, phase);

    // Staged, like the world: the media are built from what was staged when build_bvh() runs.
    REQUIRE(scene.media().empty());
    // Nor is the boundary built yet: no tree exists before build_bvh(), so a medium staged
    // after it could not leave a tree in the stats without joining the media.
    REQUIRE(scene.bvh_stats().bvh_count == 0);

    scene.build_bvh();

    REQUIRE(scene.media().size() == 1);
    // The world is empty and records no tree; the boundary's is the only one.
    REQUIRE(scene.bvh_stats().bvh_count == 1);

    // The boundary is not added to the world: a volume is not a surface, and the
    // integrator asks the media separately after its surface query. Adding
    // it to both would put a visible shell around every cloud.
    HitRecord rec;
    REQUIRE_FALSE(scene.world().hit(forward, visible, rec));

    Sampler sampler = make_sampler(102);
    const std::optional<pt::MediumEvent> event = scene.media().nearest_scattering(forward, visible, sampler);
    REQUIRE(event);
    REQUIRE(event->medium == 0);
    scene.media().fill(*event, forward, rec);
}

TEST_CASE("building the world puts every staged object in it", "[scene]") {
    Scene scene;

    const pt::TextureRef grey = scene.create_texture<SolidColor>(Color(0.5_f, 0.5_f, 0.5_f));
    const MaterialRef material = scene.create_material<Lambertian>(grey);

    // Enough spheres that the root alone cannot hold them at any supported node width.
    for (int i = 0; i < 256; ++i) {
        const Float z = 5.0_f + static_cast<Float>(i);
        scene.add_object(scene.create_object<Sphere>(Point3(0, 0, z), 0.25_f, material));
    }

    scene.build_bvh();

    // The nearest sphere sits at z = 5, so its near surface is 4.75 away.
    HitRecord rec;
    REQUIRE(scene.world().hit(forward, visible, rec));
    require_near(rec.t, 4.75_f);
    REQUIRE(rec.mat == material);

    // Spheres only, so the world is their set with nothing above it: one tree.
    // The build reports what it produced, which is what the benchmark record
    // is written from.
    REQUIRE(scene.bvh_stats().bvh_count == 1);
    REQUIRE(scene.bvh_stats().node_count > 1);
    REQUIRE(scene.bvh_stats().leaf_count > 0);
    REQUIRE(scene.bvh_stats().max_depth > 0);
}

TEST_CASE("every tree is built with the settings the scene is handed", "[scene]") {
    Scene scene;

    const pt::TextureRef grey = scene.create_texture<SolidColor>(Color(0.5_f, 0.5_f, 0.5_f));
    const MaterialRef material = scene.create_material<Lambertian>(grey);

    for (int i = 0; i < 16; ++i) {
        const Float z = 5.0_f + static_cast<Float>(i);
        scene.add_object(scene.create_object<Sphere>(Point3(0, 0, z), 0.25_f, material));
    }

    // A medium whose boundary holds two spheres: a tree of its own, which the settings must reach as well.
    const Sphere* near = scene.create_object<Sphere>(Point3(0, 0, 40), 1.0_f, material);
    const Sphere* far = scene.create_object<Sphere>(Point3(0, 0, 60), 1.0_f, material);
    scene.add_medium(scene.graph().add_group({near, far}), 0.5_f, material);

    // A traversal step no split can pay for, and no cap on leaves: every tree must come out as one leaf.
    const pt::BvhBuildSettings one_leaf{.traversal_cost = 1.0e9_f, .max_leaf_size = 1 << 20};
    scene.build_bvh(one_leaf);

    REQUIRE(scene.bvh_stats().bvh_count == 2);
    // Each tree is one leaf: one leaf apiece, and no node stored, since a tree that is one leaf holds it at its root.
    REQUIRE(scene.bvh_stats().leaf_count == 2);
    REQUIRE(scene.bvh_stats().node_count == 0);
    REQUIRE(scene.world().topology().nodes.empty());
    REQUIRE(scene.world().topology().root_leaf().has_value());

    // Kept for whoever describes the result: the benchmark record reads them from the scene, not the command line.
    REQUIRE(scene.bvh_settings().traversal_cost == one_leaf.traversal_cost);
    REQUIRE(scene.bvh_settings().max_leaf_size == one_leaf.max_leaf_size);
}

TEST_CASE("a moved scene still points at its own objects", "[scene]") {
    Scene source;

    const pt::TextureRef grey = source.create_texture<SolidColor>(Color(0.5_f, 0.5_f, 0.5_f));
    const MaterialRef material = source.create_material<Lambertian>(grey);
    source.add_object(source.create_object<Sphere>(Point3(0, 0, 5), 1.0_f, material));
    source.build_bvh();
    source.render.image_width = 321;

    const Scene moved = std::move(source);

    // The loader returns a Scene by value, so this move happens on every single
    // load. The arenas' vectors move; the objects behind their unique_ptrs do
    // not, which is the only reason the world's raw pointers survive the trip.
    HitRecord rec;
    REQUIRE(moved.world().hit(forward, visible, rec));
    require_near(rec.t, 4.0_f);
    REQUIRE(rec.mat == material);

    // Settings travel with it.
    REQUIRE(moved.render.image_width == 321);
    REQUIRE(moved.bvh_stats().bvh_count == 1);
}
