#include "pt/geometry/constant_medium.hpp"
#include "pt/geometry/media.hpp"
#include "pt/geometry/sphere.hpp"
#include "pt/materials/material_ref.hpp"
#include "pt/math/constants.hpp"
#include "pt/math/interval.hpp"
#include "pt/math/ray.hpp"
#include "pt/math/sampler.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include "support/test_support.hpp"
#include "support/top_level_support.hpp"
#include <catch2/catch_test_macros.hpp>
#include <optional>
#include <utility>
#include <vector>

namespace {

using pt::ConstantMedium;
using pt::Interval;
using pt::Media;
using pt::MediumEvent;
using pt::Point3;
using pt::Ray;
using pt::Sampler;
using pt::Sphere;
using pt::Vec3;
using pt::operator""_f;
using pt_test::consumed_draws;
using pt_test::make_sampler;
using pt_test::top_level_of;

const Interval visible{0.0_f, pt::infinity};
const Ray forward{Point3(0, 0, 0), Vec3(0, 0, 1)};

} // namespace

TEST_CASE("no media find nothing and draw nothing", "[geometry][media]") {
    // The state of every scene without media, and of a scene's media before it is built. A media-free
    // render must not pay for media in sampler draws: every golden without media relies on that.
    const Media none{};
    REQUIRE(none.empty());

    Sampler sampler = make_sampler(601);
    REQUIRE_FALSE(none.nearest_scattering(forward, visible, sampler));
    REQUIRE(consumed_draws(sampler, 601, 0));
}

TEST_CASE("the nearest medium scatters first, wherever it stands in the order", "[geometry][media]") {
    // The far cloud is handed over first, so a query that answered with the first medium to report, or the
    // last one in order, would name the wrong one. At this density a free path past a hundredth of the
    // cloud never comes up, so the event lies just inside where the ray enters the near cloud.
    const Sphere far_cloud{Point3(0, 0, 20), 1.0_f, pt::MaterialRef{}};
    const Sphere near_cloud{Point3(0, 0, 5), 1.0_f, pt::MaterialRef{}};

    std::vector<ConstantMedium> clouds;
    clouds.emplace_back(top_level_of({&far_cloud}), 1000.0_f, pt::MaterialRef{});
    clouds.emplace_back(top_level_of({&near_cloud}), 1000.0_f, pt::MaterialRef{});
    const Media media(std::move(clouds));

    Sampler sampler = make_sampler(602);
    const std::optional<MediumEvent> event = media.nearest_scattering(forward, visible, sampler);
    REQUIRE(event);
    REQUIRE(event->medium == 1);
    REQUIRE(event->t >= 4.0_f);
    REQUIRE(event->t < 4.01_f);
}
