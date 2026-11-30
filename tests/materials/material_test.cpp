#include "pt/core/hit_record.hpp"
#include "pt/materials/dielectric.hpp"
#include "pt/materials/diffuse_light.hpp"
#include "pt/materials/isotropic.hpp"
#include "pt/materials/lambertian.hpp"
#include "pt/materials/material.hpp"
#include "pt/materials/metal.hpp"
#include "pt/math/color.hpp"
#include "pt/math/constants.hpp"
#include "pt/math/sampler.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include "pt/sampling/cosine_pdf.hpp"
#include "pt/sampling/pdf_variant.hpp"
#include "pt/sampling/sphere_pdf.hpp"
#include "pt/textures/checker_texture.hpp"
#include "pt/textures/image_texture.hpp"
#include "pt/textures/solid_color.hpp"
#include "pt/textures/texture_ref.hpp"
#include "pt/textures/texture_store.hpp"
#include "support/quadrant_image.hpp"
#include "support/temp_dir.hpp"
#include "support/test_support.hpp"
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <optional>
#include <variant>

namespace {

using pt::as_pdf;
using pt::CheckerTexture;
using pt::Color;
using pt::CosinePdf;
using pt::Dielectric;
using pt::DiffuseBounce;
using pt::DiffuseLight;
using pt::dot;
using pt::Float;
using pt::HitRecord;
using pt::ImageTexture;
using pt::Isotropic;
using pt::Lambertian;
using pt::Metal;
using pt::Point3;
using pt::Sampler;
using pt::SolidColor;
using pt::SpecularBounce;
using pt::SpherePdf;
using pt::TextureKind;
using pt::TextureRef;
using pt::TextureStore;
using pt::unit_vector;
using pt::Vec3;
using pt::operator""_f;
using pt_test::consumed_draws;
using pt_test::make_sampler;
using pt_test::require_color_near;
using pt_test::require_near;
using pt_test::require_vec_near;
using pt_test::TempDir;

/// What a metal or a glass is handed for textures: they look nothing up.
const pt::TextureStore no_textures;

/// A surface at the origin whose stored normal already faces the ray, which is
/// the state every material sees: the primitives resolve orientation first.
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

} // namespace

TEST_CASE("lambertian scatters into a cosine lobe about the normal", "[materials][lambertian]") {
    TextureStore textures;
    const Lambertian material{textures.add(SolidColor{Color(0.4_f, 0.6_f, 0.8_f)})};

    const HitRecord rec = surface(Vec3(0, 1, 0));
    Sampler sampler = make_sampler(71);

    const auto scattered = material.scatter(Vec3(0, -1, 0), rec, textures, sampler);
    REQUIRE(scattered.has_value());

    require_color_near(scattered->attenuation, Color(0.4_f, 0.6_f, 0.8_f));

    // A diffuse bounce hands back a distribution, not a direction: the integrator
    // mixes it with the light-sampling PDF and only then draws. That is the whole
    // reason ScatterRecord is a variant.
    REQUIRE(std::holds_alternative<DiffuseBounce>(scattered->bounce));
    const DiffuseBounce& bounce = std::get<DiffuseBounce>(scattered->bounce);
    REQUIRE(std::holds_alternative<CosinePdf>(bounce.sampling_pdf));

    // The lobe is built about the surface normal, so straight up carries the
    // maximum density and grazing carries none.
    require_near(as_pdf(bounce.sampling_pdf).value(Vec3(0, 1, 0)), 1.0_f / pt::pi);
    require_near(as_pdf(bounce.sampling_pdf).value(Vec3(1, 0, 0)), 0.0_f);

    // No draw is taken here. Scattering decides the shape; sampling happens later.
    REQUIRE(consumed_draws(sampler, 71, 0));
}

TEST_CASE("lambertian's density matches the lobe it samples from", "[materials][lambertian]") {
    TextureStore textures;
    const Lambertian material{textures.add(SolidColor{Color(0.5_f, 0.5_f, 0.5_f)})};

    const HitRecord rec = surface(Vec3(0, 1, 0));
    const Vec3 incoming{0, -1, 0};

    Sampler sampler = make_sampler(72);
    const auto scattered = material.scatter(incoming, rec, textures, sampler);
    const DiffuseBounce& bounce = std::get<DiffuseBounce>(scattered->bounce);

    // The BRDF's density and the PDF the material offers to sample it with are
    // the same function. Their ratio is therefore exactly one, which is why a
    // purely diffuse bounce adds no variance of its own - and why the two
    // drifting apart would give a plausible but wrong image rather than an
    // obviously broken one.
    const std::array directions = {Vec3(0, 1, 0), Vec3(1, 1, 0), Vec3(0.2_f, 0.9_f, -0.3_f), Vec3(3, 4, 0)};

    for (const Vec3& direction : directions) {
        require_near(material.scattering_pdf(incoming, rec, direction), as_pdf(bounce.sampling_pdf).value(direction));
    }

    // 60 degrees off the normal: cos/pi.
    require_near(material.scattering_pdf(incoming, rec, Vec3(std::sqrt(3.0_f), 1, 0)), 0.5_f / pt::pi);

    // Below the surface the density is clamped, not negative. A negative density
    // would come back as negative radiance and no amount of averaging removes it.
    require_near(material.scattering_pdf(incoming, rec, Vec3(0, -1, 0)), 0.0_f);
}

TEST_CASE("lambertian looks its colour up where the ray landed", "[materials][lambertian]") {
    const TempDir dir("pt_material");
    TextureStore textures;
    const TextureRef image = textures.add(ImageTexture{pt_test::write_quadrant_image(dir.path()).string()});
    const TextureRef black = textures.add(SolidColor{Color(0, 0, 0)});
    const TextureRef blue = textures.add(SolidColor{Color(0, 0, 1)});
    const TextureRef by_point = textures.add(CheckerTexture{1.0_f, black, blue});

    Sampler sampler = make_sampler(73);
    const Vec3 incoming{0, -1, 0};

    // uv reaches the texture as the record holds it: (0.25, 0.75) is the image's
    // top-left red, (0.75, 0.25) its bottom-right white. Swapped coordinates exchange
    // the two; a lost u turns the second blue, a lost v the first.
    HitRecord rec = surface(Vec3(0, 1, 0));
    const auto top_left = Lambertian{image}.scatter(incoming, rec, textures, sampler);
    REQUIRE(top_left.has_value());
    require_color_near(top_left->attenuation, Color(1, 0, 0), 1e-2);

    rec.u = 0.75_f;
    rec.v = 0.25_f;
    const auto bottom_right = Lambertian{image}.scatter(incoming, rec, textures, sampler);
    REQUIRE(bottom_right.has_value());
    require_color_near(bottom_right->attenuation, Color(1, 1, 1), 1e-2);

    // And so does the world position, for the solid textures that ignore uv: (4, -5, 6)
    // lies in a cell whose indices sum to 5, an odd cell. A point left at the origin
    // would read the even one, black.
    rec.p = Point3(4, -5, 6);
    const auto by_cell = Lambertian{by_point}.scatter(incoming, rec, textures, sampler);
    REQUIRE(by_cell.has_value());
    require_color_near(by_cell->attenuation, Color(0, 0, 1));
}

TEST_CASE("a polished metal reflects exactly", "[materials][metal]") {
    const Metal mirror{Color(0.9_f, 0.9_f, 0.9_f), 0.0_f};
    const HitRecord rec = surface(Vec3(0, 1, 0));

    Sampler sampler = make_sampler(74);
    const auto scattered = mirror.scatter(Vec3(1, -1, 0), rec, no_textures, sampler);

    REQUIRE(scattered.has_value());
    require_color_near(scattered->attenuation, Color(0.9_f, 0.9_f, 0.9_f));

    // A specular bounce is a single direction, so it comes back as one rather
    // than as a distribution and skips the PDF machinery altogether. Where it
    // leaves from is the integrator's to decide.
    REQUIRE(std::holds_alternative<SpecularBounce>(scattered->bounce));
    const Vec3& out = std::get<SpecularBounce>(scattered->bounce).direction;

    // Mirrored about the normal: the tangential component survives, the normal
    // component flips.
    require_vec_near(unit_vector(out), unit_vector(Vec3(1, 1, 0)));

    // Nothing was drawn: the offset is skipped entirely rather than multiplied
    // by zero, so a mirror leaves the stream where it found it.
    REQUIRE(consumed_draws(sampler, 74, 0));
}

TEST_CASE("fuzz is clamped to a usable range", "[materials][metal]") {
    const HitRecord rec = surface(Vec3(0, 1, 0));
    const Vec3 incoming{1, -1, 0};

    // Below zero it would subtract from the reflected direction and tilt every
    // highlight in one direction; above one the offset dominates the reflection
    // entirely and most samples end up rejected below the surface.
    const Metal negative{Color(1, 1, 1), -3.0_f};
    Sampler sampler = make_sampler(76);
    const auto scattered = negative.scatter(incoming, rec, no_textures, sampler);
    require_vec_near(unit_vector(std::get<SpecularBounce>(scattered->bounce).direction), unit_vector(Vec3(1, 1, 0)));

    // Clamped to zero, so it behaves as a polished mirror in every respect,
    // including leaving the sampler untouched.
    REQUIRE(consumed_draws(sampler, 76, 0));

    const Metal rough{Color(1, 1, 1), 5.0_f};
    Sampler rough_sampler = make_sampler(77);
    int accepted = 0;
    for (int i = 0; i < 256; ++i) {
        if (rough.scatter(incoming, rec, no_textures, rough_sampler).has_value()) ++accepted;
    }

    // A fuzz of five behaves as a fuzz of one: a hemisphere's worth of spread,
    // with roughly half the offsets pushing the direction below the surface.
    REQUIRE(accepted > 64);
    REQUIRE(accepted < 250);
}

TEST_CASE("a fuzzed reflection below the surface is absorbed", "[materials][metal]") {
    const Metal rough{Color(1, 1, 1), 1.0_f};

    // Grazing incidence: the reflected direction lies almost in the surface, so a
    // full-strength offset frequently pushes it underneath.
    const HitRecord rec = surface(Vec3(0, 1, 0));
    const Vec3 grazing{1, -0.05_f, 0};

    Sampler sampler = make_sampler(78);
    int absorbed = 0;

    for (int i = 0; i < 256; ++i) {
        const auto scattered = rough.scatter(grazing, rec, no_textures, sampler);
        if (!scattered.has_value()) {
            ++absorbed;
            continue;
        }

        // Whatever comes back has to leave the surface. A ray scattered into the
        // geometry immediately hits its own surface from inside and turns into a
        // black speck.
        const Vec3& out = std::get<SpecularBounce>(scattered->bounce).direction;
        REQUIRE(dot(out, rec.normal) > 0.0_f);
    }

    REQUIRE(absorbed > 0);
}

TEST_CASE("glass is colourless and always specular", "[materials][dielectric]") {
    const Dielectric glass{1.5_f};
    const HitRecord rec = surface(Vec3(0, 0, -1));

    Sampler sampler = make_sampler(79);
    const auto scattered = glass.scatter(Vec3(0, 0, 1), rec, no_textures, sampler);

    REQUIRE(scattered.has_value());

    // Attenuation is exactly white: this model has no absorption inside the
    // medium, so a thick glass sphere is as bright as a thin one.
    require_color_near(scattered->attenuation, Color(1, 1, 1));
    REQUIRE(std::holds_alternative<SpecularBounce>(scattered->bounce));
}

TEST_CASE("total internal reflection needs no random number", "[materials][dielectric]") {
    const Dielectric glass{1.5_f};

    // Leaving the glass at 45 degrees: front_face is false, so the ratio is the
    // index itself and 1.5 * sin(45) exceeds one - there is no outgoing angle.
    const HitRecord rec = surface(Vec3(0, 0, -1), false);
    const Float diagonal = 1.0_f / std::sqrt(2.0_f);
    const Vec3 incoming{diagonal, 0, diagonal};

    Sampler sampler = make_sampler(80);
    const auto scattered = glass.scatter(incoming, rec, no_textures, sampler);

    const Vec3& out = std::get<SpecularBounce>(scattered->bounce).direction;
    require_vec_near(out, Vec3(diagonal, 0, -diagonal), 1e-3);

    // The Fresnel coin is only flipped when refraction is possible: the guard is
    // the left operand of a short-circuiting ||. Drawing here anyway would still
    // render correctly, and would shift the RNG stream for every path that grazes
    // a glass surface.
    REQUIRE(consumed_draws(sampler, 80, 0));
}

TEST_CASE("four percent reflects at normal incidence", "[materials][dielectric]") {
    const Dielectric glass{1.5_f};
    const HitRecord rec = surface(Vec3(0, 0, -1));
    const Vec3 incoming{0, 0, 1};

    Sampler sampler = make_sampler(81);
    constexpr int samples = 4096;
    int reflected = 0;

    for (int i = 0; i < samples; ++i) {
        const auto scattered = glass.scatter(incoming, rec, no_textures, sampler);
        const Vec3& out = std::get<SpecularBounce>(scattered->bounce).direction;

        // Straight through, or straight back.
        if (out.z() < 0.0_f) ++reflected;
    }

    // Schlick's r0 for an index of 1.5 is ((1 - 1/1.5) / (1 + 1/1.5))^2 = 0.04.
    // That number is why a window is a window and not a mirror, and it is the one
    // place the refraction index shows up on its own rather than as a ratio, so a
    // sign or an inversion error moves it visibly.
    const double fraction = static_cast<double>(reflected) / static_cast<double>(samples);
    REQUIRE(fraction > 0.025);
    REQUIRE(fraction < 0.055);
}

TEST_CASE("refraction bends by Snell's law", "[materials][dielectric]") {
    const Dielectric glass{1.5_f};

    // Entering the glass at 45 degrees.
    const HitRecord rec = surface(Vec3(0, 0, -1));
    const Float diagonal = 1.0_f / std::sqrt(2.0_f);
    const Vec3 incoming{diagonal, 0, diagonal};

    // sin(out) = sin(45) / 1.5 = 0.4714, so the transmitted direction is
    // (0.4714, 0, 0.8819) - bent towards the normal on the way in.
    const Vec3 expected(0.4714045_f, 0, 0.8819171_f);

    Sampler sampler = make_sampler(82);
    int refracted = 0;

    for (int i = 0; i < 64; ++i) {
        const auto scattered = glass.scatter(incoming, rec, no_textures, sampler);
        const Vec3& out = std::get<SpecularBounce>(scattered->bounce).direction;

        // Every outgoing direction is a unit vector, whichever branch produced it.
        require_near(out.length(), 1.0_f, 1e-3);

        if (out.z() > 0.0_f) {
            require_vec_near(out, expected, 1e-3);
            ++refracted;
        }
    }

    // Reflection is the rare branch at this angle, but it does happen; this is
    // about the common one being right.
    REQUIRE(refracted > 55);
}

TEST_CASE("a light emits from its front and scatters nothing", "[materials][diffuse_light]") {
    const TempDir dir("pt_material");
    TextureStore textures;
    const DiffuseLight light{textures.add(SolidColor{Color(4, 3, 2)})};

    const Vec3 incoming{0, -1, 0};
    Sampler sampler = make_sampler(83);

    // A light absorbs every path that reaches it: the path ends there and its
    // contribution is the emitted term. Returning a bounce instead would let a
    // path continue through the lamp.
    REQUIRE_FALSE(light.scatter(incoming, surface(Vec3(0, 1, 0)), textures, sampler).has_value());
    REQUIRE(consumed_draws(sampler, 83, 0));

    // Emission is above one on purpose - that is what makes it a light rather
    // than a bright surface, and why the film needs tone mapping at all.
    const HitRecord front = surface(Vec3(0, 1, 0));
    require_color_near(light.emitted(incoming, front, textures), Color(4, 3, 2));

    // The back is dark, so a ceiling lamp does not light the space above it and
    // an emissive quad works as a one-sided panel.
    const HitRecord back = surface(Vec3(0, -1, 0), false);
    require_color_near(light.emitted(incoming, back, textures), Color(0, 0, 0));

    // An emitter looks its colour up where it was met, as a surface does: the
    // record's (0.25, 0.75) is the image's top-left red.
    const DiffuseLight screen{textures.add(ImageTexture{pt_test::write_quadrant_image(dir.path()).string()})};
    require_color_near(screen.emitted(incoming, front, textures), Color(1, 0, 0), 1e-2);
}

TEST_CASE("an isotropic medium scatters over the whole sphere", "[materials][isotropic]") {
    TextureStore textures;
    const Isotropic phase{textures.add(SolidColor{Color(0.7_f, 0.7_f, 0.7_f)})};

    const HitRecord rec = surface(Vec3(1, 0, 0));
    const Vec3 incoming{0, 0, 1};

    Sampler sampler = make_sampler(84);
    const auto scattered = phase.scatter(incoming, rec, textures, sampler);

    REQUIRE(scattered.has_value());
    require_color_near(scattered->attenuation, Color(0.7_f, 0.7_f, 0.7_f));

    const DiffuseBounce& bounce = std::get<DiffuseBounce>(scattered->bounce);
    REQUIRE(std::holds_alternative<SpherePdf>(bounce.sampling_pdf));
    REQUIRE(consumed_draws(sampler, 84, 0));

    // Uniform over the sphere: 1 / 4pi in every direction, including backwards.
    // The arbitrary normal the medium wrote into the record is never consulted,
    // which is why it can be arbitrary.
    constexpr Float uniform = 1.0_f / (4.0_f * pt::pi);
    require_near(phase.scattering_pdf(incoming, rec, Vec3(0, 0, 1)), uniform);
    require_near(phase.scattering_pdf(incoming, rec, Vec3(0, 0, -1)), uniform);
    require_near(as_pdf(bounce.sampling_pdf).value(Vec3(0, 1, 0)), uniform);
}

TEST_CASE("a shading normal facing away still scatters a finite direction", "[materials][dielectric]") {
    // Not a regression: the configuration itself is untested elsewhere. An
    // interpolated normal past a silhouette leaves the cosine outside [-1, 1], and
    // everything downstream of it has to stay finite.
    const Dielectric glass{1.5_f};

    HitRecord rec;
    rec.p = Point3(0, 0, 0);
    rec.normal = Vec3(0, 0, 1); // pointing the same way the ray travels
    rec.geometric_normal = Vec3(0, 0, -1);
    rec.front_face = true;

    Sampler sampler = make_sampler(601);
    const auto scattered = glass.scatter(Vec3(0, 0, 1), rec, no_textures, sampler);

    REQUIRE(scattered.has_value());
    const Vec3& out = std::get<SpecularBounce>(scattered->bounce).direction;
    REQUIRE(std::isfinite(out.x()));
    REQUIRE(std::isfinite(out.y()));
    REQUIRE(std::isfinite(out.z()));
}

TEST_CASE("a material reads uv only through a texture that does", "[materials]") {
    // A sphere's coordinates are computed only for a material that answers yes, so a wrong no would show up as a
    // texture sampled at one corner of its image. A wrong yes only costs time, which is why an unsure answer is yes.
    // Only the refs' bits are read here; nothing is looked up through them.
    const TextureRef solid(TextureKind::solid_color, 0, false);
    const TextureRef image(TextureKind::image, 0, true);

    REQUIRE_FALSE(Lambertian{solid}.reads_uv());
    REQUIRE(Lambertian{image}.reads_uv());
    REQUIRE_FALSE(DiffuseLight{solid}.reads_uv());
    REQUIRE(DiffuseLight{image}.reads_uv());
    REQUIRE_FALSE(Isotropic{solid}.reads_uv());
    REQUIRE(Isotropic{image}.reads_uv());

    // Neither looks anything up.
    REQUIRE_FALSE(Metal{Color(1, 1, 1), 0.0_f}.reads_uv());
    REQUIRE_FALSE(Dielectric{1.5_f}.reads_uv());
}
