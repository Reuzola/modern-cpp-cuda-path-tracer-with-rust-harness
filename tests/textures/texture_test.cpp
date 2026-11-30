#include "pt/math/color.hpp"
#include "pt/math/sampler.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include "pt/textures/checker_texture.hpp"
#include "pt/textures/image_texture.hpp"
#include "pt/textures/noise_texture.hpp"
#include "pt/textures/solid_color.hpp"
#include "pt/textures/texture_ref.hpp"
#include "pt/textures/texture_store.hpp"
#include "support/log_silencer.hpp"
#include "support/quadrant_image.hpp"
#include "support/temp_dir.hpp"
#include "support/test_support.hpp"
#include <catch2/catch_test_macros.hpp>

namespace {

using pt::CheckerTexture;
using pt::Color;
using pt::ImageTexture;
using pt::NoiseTexture;
using pt::Point3;
using pt::SolidColor;
using pt::TextureKind;
using pt::TextureRef;
using pt::TextureStore;
using pt::operator""_f;
using pt_test::LogSilencer;
using pt_test::require_color_near;
using pt_test::TempDir;

const Color white{1.0_f, 1.0_f, 1.0_f};
const Color black{0.0_f, 0.0_f, 0.0_f};

/// A unit checker, even cells white and odd cells black. Members are initialised in
/// order, so every ref below is taken from the store above it.
struct UnitChecker {
    TextureStore store;
    TextureRef even = store.add(SolidColor{white});
    TextureRef odd = store.add(SolidColor{black});
    TextureRef checker = store.add(CheckerTexture{1.0_f, even, odd});

    [[nodiscard]] Color at(const Point3& p) const { return store.value(checker, 0.0_f, 0.0_f, p); }
};

} // namespace

TEST_CASE("a solid colour ignores where it is asked about", "[textures][solid_color]") {
    const SolidColor red{Color(1.0_f, 0.0_f, 0.0_f)};

    require_color_near(red.value(0.0_f, 0.0_f, Point3(0, 0, 0)), Color(1.0_f, 0.0_f, 0.0_f));
    require_color_near(red.value(0.7_f, 0.3_f, Point3(9, -4, 2)), Color(1.0_f, 0.0_f, 0.0_f));

    // The channel constructor is a convenience over the Color one, not a second
    // implementation.
    const SolidColor channels{0.25_f, 0.5_f, 0.75_f};
    require_color_near(channels.value(0.0_f, 0.0_f, Point3(0, 0, 0)), Color(0.25_f, 0.5_f, 0.75_f));
}

TEST_CASE("a ref counts its index within its own kind", "[textures][store]") {
    const UnitChecker f;

    // Two solid colours, then the first checker: a shared counter would have given
    // the checker index 2.
    REQUIRE(f.even.kind() == TextureKind::solid_color);
    REQUIRE(f.even.index() == 0);
    REQUIRE(f.odd.index() == 1);
    REQUIRE(f.checker.kind() == TextureKind::checker);
    REQUIRE(f.checker.index() == 0);
}

TEST_CASE("the checker alternates on every axis", "[textures][checker]") {
    const UnitChecker f;

    // Cells are unit cubes at this scale, and the parity is the sum of the three
    // cell indices - so stepping one cell along any single axis flips the colour.
    require_color_near(f.at(Point3(0.5_f, 0.5_f, 0.5_f)), white);
    require_color_near(f.at(Point3(1.5_f, 0.5_f, 0.5_f)), black);
    require_color_near(f.at(Point3(0.5_f, 1.5_f, 0.5_f)), black);
    require_color_near(f.at(Point3(0.5_f, 0.5_f, 1.5_f)), black);

    // Two steps returns to the original colour.
    require_color_near(f.at(Point3(1.5_f, 1.5_f, 0.5_f)), white);
}

TEST_CASE("cells are half-open, so the boundary belongs to the next cell", "[textures][checker]") {
    const UnitChecker f;

    // floor() puts an exact integer coordinate at the start of the higher cell.
    require_color_near(f.at(Point3(0.999_f, 0.5_f, 0.5_f)), white);
    require_color_near(f.at(Point3(1.0_f, 0.5_f, 0.5_f)), black);
}

TEST_CASE("the pattern keeps alternating through the origin", "[textures][checker]") {
    const UnitChecker f;

    // The parity test is `sum % 2 == 0`, and in C++ a negative dividend gives a
    // negative remainder - so an odd negative sum compares unequal to zero and
    // lands on the odd branch, which is the right answer. Written down because
    // the line looks like a bug and is not: rewriting it as `% 2 != 0` or as a
    // bitmask would change the pattern on one side of the origin only.
    require_color_near(f.at(Point3(-0.5_f, 0.5_f, 0.5_f)), black);
    require_color_near(f.at(Point3(-1.5_f, 0.5_f, 0.5_f)), white);
    require_color_near(f.at(Point3(-2.5_f, 0.5_f, 0.5_f)), black);

    // Two negative axes at once: the sum is even and the cell is an even one.
    require_color_near(f.at(Point3(-0.5_f, -0.5_f, 0.5_f)), white);
}

TEST_CASE("the scale is the size of a cell", "[textures][checker]") {
    TextureStore store;
    const TextureRef even = store.add(SolidColor{white});
    const TextureRef odd = store.add(SolidColor{black});
    const TextureRef checker = store.add(CheckerTexture{2.0_f, even, odd});

    // Stored as its reciprocal so the hot path multiplies instead of dividing.
    // A cell is two units wide here, so the flip that happened at x = 1 above now
    // happens at x = 2.
    require_color_near(store.value(checker, 0, 0, Point3(1.5_f, 0.5_f, 0.5_f)), white);
    require_color_near(store.value(checker, 0, 0, Point3(2.5_f, 0.5_f, 0.5_f)), black);
}

TEST_CASE("the checker names a child and leaves the lookup to it", "[textures][checker]") {
    const TempDir dir("pt_texture");
    TextureStore store;
    const TextureRef image = store.add(ImageTexture{pt_test::write_quadrant_image(dir.path()).string()});
    const TextureRef dark = store.add(SolidColor{black});
    const TextureRef checker = store.add(CheckerTexture{1.0_f, image, dark});
    const CheckerTexture picker{1.0_f, image, dark};

    // The choice is the child itself, ref for ref: nothing is evaluated to make it.
    REQUIRE(picker.pick(Point3(0.5_f, 0.5_f, 0.5_f)) == image);
    REQUIRE(picker.pick(Point3(1.5_f, 0.5_f, 0.5_f)) == dark);

    // In an even cell the image answers, with the surface's own uv: top-left red at
    // (0.25, 0.75), bottom-right white at (0.75, 0.25). Swapped coordinates exchange
    // the two answers; a lost u turns the second blue, a lost v the first.
    const Point3 even_cell(0.5_f, 0.5_f, 0.5_f);
    require_color_near(store.value(checker, 0.25_f, 0.75_f, even_cell), Color(1, 0, 0), 1e-2);
    require_color_near(store.value(checker, 0.75_f, 0.25_f, even_cell), Color(1, 1, 1), 1e-2);
}

TEST_CASE("the checker is a solid texture, not a surface pattern", "[textures][checker]") {
    const UnitChecker f;

    // Driven by the world position alone. That is why the pattern is continuous
    // across two touching objects, and why it slides over a moving sphere rather
    // than travelling with it.
    require_color_near(f.store.value(f.checker, 0.0_f, 0.0_f, Point3(0.5_f, 0.5_f, 0.5_f)), white);
    require_color_near(f.store.value(f.checker, 0.9_f, 0.1_f, Point3(0.5_f, 0.5_f, 0.5_f)), white);
}

TEST_CASE("a checker of checkers resolves to a leaf", "[textures][checker]") {
    TextureStore store;
    const TextureRef light = store.add(SolidColor{white});
    const TextureRef dark = store.add(SolidColor{black});
    const TextureRef fine = store.add(CheckerTexture{0.5_f, light, dark});
    const TextureRef coarse = store.add(CheckerTexture{1.0_f, fine, dark});

    // An even coarse cell hands the lookup to the fine checker, whose half-unit
    // cells split it: white at a quarter, black at three quarters. A lookup that
    // stopped after one pick would treat the fine checker as a leaf.
    require_color_near(store.value(coarse, 0, 0, Point3(0.25_f, 0.25_f, 0.25_f)), white);
    require_color_near(store.value(coarse, 0, 0, Point3(0.75_f, 0.25_f, 0.25_f)), black);

    // An odd coarse cell answers directly.
    require_color_near(store.value(coarse, 0, 0, Point3(1.5_f, 0.5_f, 0.5_f)), black);
}

TEST_CASE("a texture says whether it reads uv", "[textures]") {
    const LogSilencer silence; // The image below is never found; its sentinel is enough.
    pt::Sampler sampler = pt_test::make_sampler(91);
    TextureStore store;

    const TextureRef red = store.add(SolidColor{Color(1, 0, 0)});
    const TextureRef noise = store.add(NoiseTexture{4.0_f, sampler});
    const TextureRef image = store.add(ImageTexture{"definitely_not_a_file.png"});

    // A colour from nothing, or from the point alone; an image from uv alone.
    REQUIRE_FALSE(red.reads_uv());
    REQUIRE_FALSE(noise.reads_uv());
    REQUIRE(image.reads_uv());

    // A checker picks its cell from the point and leaves the lookup to the child it
    // picked: it reads uv exactly when one of its children does, on either side.
    REQUIRE_FALSE(store.add(CheckerTexture{1.0_f, red, red}).reads_uv());
    REQUIRE(store.add(CheckerTexture{1.0_f, red, image}).reads_uv());
    REQUIRE(store.add(CheckerTexture{1.0_f, image, red}).reads_uv());

    // A ref made without a store gives the safe answer.
    REQUIRE(TextureRef{}.reads_uv());
}

TEST_CASE("a texture ref keeps its fields apart in its one word", "[textures][store]") {
    // As for material refs: each field at its extreme next to the others at theirs.
    const TextureRef high(TextureKind::image, TextureRef::max_index, false);
    REQUIRE(high.kind() == TextureKind::image);
    REQUIRE(high.index() == TextureRef::max_index);
    REQUIRE_FALSE(high.reads_uv());

    const TextureRef low(TextureKind::solid_color, 0, true);
    REQUIRE(low.kind() == TextureKind::solid_color);
    REQUIRE(low.index() == 0);
    REQUIRE(low.reads_uv());
    REQUIRE(TextureRef{} == low);
}
