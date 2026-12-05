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
#include <array>
#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <utility>
#include <vector>

namespace {

using pt::ConstantMedium;
using pt::Float;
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
using pt_test::same_bits;
using pt_test::top_level_of;

const Interval visible{0.0_f, pt::infinity};
const Ray forward{Point3(0, 0, 0), Vec3(0, 0, 1)};

// Three clouds around the origin, the ray's start, with different densities: every one is crossed by every
// query, so every one draws, and the denser two win most often. Built afresh for each caller because a
// medium owns its boundary tree and cannot be copied.
[[nodiscard]] std::vector<ConstantMedium> overlapping_clouds(const Sphere& small, const Sphere& large) {
    std::vector<ConstantMedium> clouds;
    clouds.emplace_back(top_level_of({&large}), 0.5_f, pt::MaterialRef{});
    clouds.emplace_back(top_level_of({&small}), 2.0_f, pt::MaterialRef{});
    clouds.emplace_back(top_level_of({&large}), 1.0_f, pt::MaterialRef{});
    return clouds;
}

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

TEST_CASE("media take one draw from the path per query, whether crossed or not", "[geometry][media]") {
    // The path pays one draw for the key and nothing else: each medium draws from its own stream. A query
    // that crosses nothing pays the same as one that crosses a cloud, so which media a segment meets - and,
    // once a tree culls, which ones it visits - can never shift the draws of the path's later bounces.
    const Sphere off_the_ray{Point3(5, 0, 5), 1.0_f, pt::MaterialRef{}};
    const Sphere on_the_ray{Point3(0, 0, 5), 1.0_f, pt::MaterialRef{}};

    std::vector<ConstantMedium> clouds;
    clouds.emplace_back(top_level_of({&off_the_ray}), 1.0_f, pt::MaterialRef{});
    clouds.emplace_back(top_level_of({&on_the_ray}), 1.0_f, pt::MaterialRef{});
    const Media media(std::move(clouds));

    Sampler missing = make_sampler(603);
    const Ray sideways(Point3(0, 0, 0), Vec3(0, 1, 0));
    REQUIRE_FALSE(media.nearest_scattering(sideways, visible, missing));
    REQUIRE(consumed_draws(missing, 603, 1));

    Sampler crossing = make_sampler(604);
    static_cast<void>(media.nearest_scattering(forward, visible, crossing));
    REQUIRE(consumed_draws(crossing, 604, 1));
}

TEST_CASE("the media's answer is the nearest of their own answers", "[geometry][media]") {
    // The contract that frees the query from its order, checked against the definition: draw the key as the
    // query does, ask each medium alone with the stream its id is owed, and take the nearest, the lower id on
    // a tie. Any order of visits, and any culling of media that lose, must give exactly this.
    const Sphere small{Point3(0, 0, 0), 2.0_f, pt::MaterialRef{}};
    const Sphere large{Point3(0, 0, 0), 50.0_f, pt::MaterialRef{}};
    const Media media(overlapping_clouds(small, large));
    const std::vector<ConstantMedium> alone = overlapping_clouds(small, large);

    for (std::uint64_t query = 0; query < 2000; ++query) {
        Sampler path = make_sampler(700 + query);
        Sampler reference = make_sampler(700 + query);
        const std::uint32_t key = reference.next_uint32();

        std::optional<MediumEvent> expected;
        for (std::uint32_t id = 0; id < alone.size(); ++id) {
            Sampler stream(pt::substream_seed(key, id));
            const std::optional<Float> t = alone[id].sample_distance(forward, visible, stream);
            if (t && (!expected || *t < expected->t)) expected = MediumEvent{.t = *t, .medium = id};
        }

        CAPTURE(query);
        const std::optional<MediumEvent> actual = media.nearest_scattering(forward, visible, path);
        REQUIRE(actual.has_value() == expected.has_value());
        if (!expected) continue;
        REQUIRE(same_bits(actual->t, expected->t));
        REQUIRE(actual->medium == expected->medium);
    }
}

TEST_CASE("overlapping media scatter as one with their densities summed", "[geometry][media]") {
    // Independent free paths in overlapping media: the nearest is exponential at the summed density, 3.5 here,
    // and medium i wins with probability density_i / 3.5. Streams that shared a uniform would instead give the
    // densest medium every event, at a mean of 1 / 2 instead of 1 / 3.5. The small cloud's radius, 2, is seven
    // mean free paths out, so it truncates almost nothing; the large one's, at 50, nothing at all.
    const Sphere small{Point3(0, 0, 0), 2.0_f, pt::MaterialRef{}};
    const Sphere large{Point3(0, 0, 0), 50.0_f, pt::MaterialRef{}};
    const Media media(overlapping_clouds(small, large));

    Sampler path = make_sampler(605);
    constexpr int queries = 20000;
    double distance_sum = 0.0;
    std::array<int, 3> wins{};

    for (int i = 0; i < queries; ++i) {
        const std::optional<MediumEvent> event = media.nearest_scattering(forward, visible, path);
        REQUIRE(event);
        distance_sum += pt_test::widen(event->t);
        ++wins[event->medium];
    }

    // Standard errors over 20000 queries: 0.0018 on the mean, at most 0.0035 on a share. Both bounds sit at
    // five to six of those, wide enough for any seed and far tighter than either failure above.
    const double mean = distance_sum / queries;
    REQUIRE(std::abs(mean - 1.0 / 3.5) < 0.01);
    REQUIRE(std::abs(wins[0] / double(queries) - 0.5 / 3.5) < 0.02);
    REQUIRE(std::abs(wins[1] / double(queries) - 2.0 / 3.5) < 0.02);
    REQUIRE(std::abs(wins[2] / double(queries) - 1.0 / 3.5) < 0.02);
}
