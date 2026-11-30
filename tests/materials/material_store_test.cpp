#include "pt/core/hit_record.hpp"
#include "pt/materials/dielectric.hpp"
#include "pt/materials/diffuse_light.hpp"
#include "pt/materials/isotropic.hpp"
#include "pt/materials/lambertian.hpp"
#include "pt/materials/material.hpp"
#include "pt/materials/material_ref.hpp"
#include "pt/materials/material_store.hpp"
#include "pt/materials/metal.hpp"
#include "pt/math/color.hpp"
#include "pt/math/constants.hpp"
#include "pt/math/sampler.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include "pt/textures/solid_color.hpp"
#include "pt/textures/texture_ref.hpp"
#include "support/test_support.hpp"
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <optional>
#include <type_traits>

namespace {

using pt::Color;
using pt::Dielectric;
using pt::DiffuseLight;
using pt::HitRecord;
using pt::Isotropic;
using pt::Lambertian;
using pt::MaterialKind;
using pt::MaterialRef;
using pt::MaterialStore;
using pt::Metal;
using pt::Point3;
using pt::Sampler;
using pt::SolidColor;
using pt::Vec3;
using pt::operator""_f;
using pt_test::make_sampler;
using pt_test::require_color_near;
using pt_test::require_near;

/// A surface at the origin whose stored normal already faces the ray.
[[nodiscard]] HitRecord surface(const Vec3& facing_normal, bool front_face = true) {
    HitRecord rec;
    rec.p = Point3(0, 0, 0);
    rec.normal = facing_normal;
    rec.front_face = front_face;
    rec.u = 0.25_f;
    rec.v = 0.75_f;
    rec.t = 1.0_f;
    return rec;
}

/// Whether visit hands f the material as exactly the type T.
template <typename T>
[[nodiscard]] bool visits_as(const MaterialStore& store, MaterialRef ref) {
    return store.visit(ref, [](const auto& material) { return std::is_same_v<std::remove_cvref_t<decltype(material)>, T>; });
}

} // namespace

TEST_CASE("a ref counts its index within its own kind", "[materials][store]") {
    MaterialStore store;
    const pt::TextureRef grey = store.textures().add(SolidColor{Color(0.5_f, 0.5_f, 0.5_f)});

    const MaterialRef first = store.add(Lambertian{grey});
    const MaterialRef mirror = store.add(Metal{Color(1, 1, 1), 0.0_f});
    const MaterialRef second = store.add(Lambertian{grey});
    const MaterialRef glass = store.add(Dielectric{1.5_f});

    // Every kind numbers its own array from zero: a metal added between two
    // diffuse materials does not push the second one to index 2.
    REQUIRE(first.kind() == MaterialKind::lambertian);
    REQUIRE(first.index() == 0);
    REQUIRE(mirror.kind() == MaterialKind::metal);
    REQUIRE(mirror.index() == 0);
    REQUIRE(second.kind() == MaterialKind::lambertian);
    REQUIRE(second.index() == 1);
    REQUIRE(glass.kind() == MaterialKind::dielectric);
    REQUIRE(glass.index() == 0);
}

TEST_CASE("visit reaches every kind as its own type", "[materials][store]") {
    MaterialStore store;
    const pt::TextureRef grey = store.textures().add(SolidColor{Color(0.5_f, 0.5_f, 0.5_f)});

    const MaterialRef lambertian = store.add(Lambertian{grey});
    const MaterialRef metal = store.add(Metal{Color(1, 1, 1), 0.0_f});
    const MaterialRef dielectric = store.add(Dielectric{1.5_f});
    const MaterialRef light = store.add(DiffuseLight{grey});
    const MaterialRef medium = store.add(Isotropic{grey});

    // One check per switch case: two cases swapped, or one falling through to
    // the next, would hand a kind's index to another kind's array.
    REQUIRE(visits_as<Lambertian>(store, lambertian));
    REQUIRE(visits_as<Metal>(store, metal));
    REQUIRE(visits_as<Dielectric>(store, dielectric));
    REQUIRE(visits_as<DiffuseLight>(store, light));
    REQUIRE(visits_as<Isotropic>(store, medium));
}

TEST_CASE("visit reaches the entry the index names", "[materials][store]") {
    MaterialStore store;
    const pt::TextureRef red = store.textures().add(SolidColor{Color(0.9_f, 0.1_f, 0.1_f)});
    const pt::TextureRef blue = store.textures().add(SolidColor{Color(0.1_f, 0.1_f, 0.9_f)});

    const MaterialRef first = store.add(Lambertian{red});
    const MaterialRef second = store.add(Lambertian{blue});

    const HitRecord rec = surface(Vec3(0, 1, 0));
    Sampler sampler = make_sampler(201);

    // Two entries of one kind, told apart by their albedo alone: an index that
    // was ignored or off by one would answer with the other colour.
    const std::optional<pt::ScatterRecord> from_first = store.scatter(first, Vec3(0, -1, 0), rec, sampler);
    const std::optional<pt::ScatterRecord> from_second = store.scatter(second, Vec3(0, -1, 0), rec, sampler);
    REQUIRE(from_first.has_value());
    REQUIRE(from_second.has_value());
    require_color_near(from_first->attenuation, Color(0.9_f, 0.1_f, 0.1_f));
    require_color_near(from_second->attenuation, Color(0.1_f, 0.1_f, 0.9_f));
}

TEST_CASE("a ref says whether its material reads uv", "[materials][store]") {
    MaterialStore store;
    const pt::TextureRef solid = store.textures().add(SolidColor{Color(0.5_f, 0.5_f, 0.5_f)});
    const pt::TextureRef probe(pt::TextureKind::image, 0, true);

    // A fill reads this bit instead of asking the material, so the bit has to
    // carry the material's own answer for every kind that can have one.
    REQUIRE_FALSE(store.add(Lambertian{solid}).reads_uv());
    REQUIRE(store.add(Lambertian{probe}).reads_uv());
    REQUIRE_FALSE(store.add(DiffuseLight{solid}).reads_uv());
    REQUIRE(store.add(DiffuseLight{probe}).reads_uv());
    REQUIRE_FALSE(store.add(Isotropic{solid}).reads_uv());
    REQUIRE(store.add(Isotropic{probe}).reads_uv());
    REQUIRE_FALSE(store.add(Metal{Color(1, 1, 1), 0.0_f}).reads_uv());
    REQUIRE_FALSE(store.add(Dielectric{1.5_f}).reads_uv());

    // A ref made without a store - what a primitive built outside a scene
    // carries - gives the safe answer.
    REQUIRE(MaterialRef{}.reads_uv());
}

TEST_CASE("a kind that does not emit or carry a density answers as if it did", "[materials][store]") {
    MaterialStore store;
    const pt::TextureRef grey = store.textures().add(SolidColor{Color(0.5_f, 0.5_f, 0.5_f)});
    const pt::TextureRef glow = store.textures().add(SolidColor{Color(4, 3, 2)});

    const MaterialRef diffuse = store.add(Lambertian{grey});
    const MaterialRef mirror = store.add(Metal{Color(1, 1, 1), 0.0_f});
    const MaterialRef light = store.add(DiffuseLight{glow});

    const HitRecord rec = surface(Vec3(0, 1, 0));
    const Vec3 incoming{0, -1, 0};

    // Black from everything but a light, and the light's own colour from its front.
    require_color_near(store.emitted(diffuse, incoming, rec), Color(0, 0, 0));
    require_color_near(store.emitted(mirror, incoming, rec), Color(0, 0, 0));
    require_color_near(store.emitted(light, incoming, rec), Color(4, 3, 2));

    // A specular kind has no density: zero, which the integrator never divides by.
    // A diffuse one answers with its own lobe, cos/pi, here at 60 degrees.
    require_near(store.scattering_pdf(mirror, incoming, rec, Vec3(0, 1, 0)), 0.0_f);
    require_near(store.scattering_pdf(diffuse, incoming, rec, Vec3(std::sqrt(3.0_f), 1, 0)), 0.5_f / pt::pi);
}

TEST_CASE("refs compare by what they name", "[materials][store]") {
    MaterialStore store;
    const pt::TextureRef grey = store.textures().add(SolidColor{Color(0.5_f, 0.5_f, 0.5_f)});

    const MaterialRef a = store.add(Lambertian{grey});
    const MaterialRef b = store.add(Lambertian{grey});
    const MaterialRef copy = a;

    // Two materials built alike are still two materials: a mesh cached under
    // one must not be handed out for the other.
    REQUIRE(copy == a);
    REQUIRE(a != b);
    REQUIRE((a < b) != (b < a));
}

TEST_CASE("a ref keeps its fields apart in its one word", "[materials][store]") {
    // Each field at its extreme next to the others at theirs: an index that reached into
    // the flag or the kind bits, or a kind into the flag, shows in one of the three reads.
    const MaterialRef high(MaterialKind::isotropic, MaterialRef::max_index, false);
    REQUIRE(high.kind() == MaterialKind::isotropic);
    REQUIRE(high.index() == MaterialRef::max_index);
    REQUIRE_FALSE(high.reads_uv());

    const MaterialRef low(MaterialKind::lambertian, 0, true);
    REQUIRE(low.kind() == MaterialKind::lambertian);
    REQUIRE(low.index() == 0);
    REQUIRE(low.reads_uv());

    // The ref a primitive built without a scene carries.
    REQUIRE(MaterialRef{} == low);
}
