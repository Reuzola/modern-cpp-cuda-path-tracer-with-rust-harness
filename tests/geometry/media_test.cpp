#include "pt/geometry/constant_medium.hpp"
#include "pt/geometry/media.hpp"
#include "pt/geometry/sphere.hpp"
#include "pt/geometry/top_level_bvh.hpp"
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
#include <limits>
#include <optional>
#include <span>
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

// The definition every query answers to: each medium alone, drawing from the stream its id is owed under
// `key`, and the nearest of their answers, the lower id on a tie (ids ascend here, so strictly nearer suffices).
[[nodiscard]] std::optional<MediumEvent> nearest_by_definition(std::span<const ConstantMedium> alone, const Ray& r,
                                                               const Interval& ray_t, std::uint32_t key) {
    std::optional<MediumEvent> nearest;
    for (std::uint32_t id = 0; id < alone.size(); ++id) {
        Sampler stream(pt::substream_seed(key, id));
        const std::optional<Float> t = alone[id].sample_distance(r, ray_t, stream);
        if (t && (!nearest || *t < nearest->t)) nearest = MediumEvent{.t = *t, .medium = id};
    }
    return nearest;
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
        const std::optional<MediumEvent> expected = nearest_by_definition(alone, forward, visible, key);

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

TEST_CASE("a field of media answers as each would alone", "[geometry][media]") {
    // Enough clouds that a ray's segment reaches few of them, scattered so that a ray crosses a few, misses most and often
    // ends before some it would reach: every way the tree can drop a medium or meet them out of order comes up,
    // and each answer must still be the definition's, bit for bit.
    Sampler scene = make_sampler(606);
    std::vector<Sphere> spheres;
    spheres.reserve(40); // The trees point at the spheres: they must not move.
    for (int i = 0; i < 40; ++i) {
        const Float x = scene.next_scalar(-10.0_f, 10.0_f);
        const Float y = scene.next_scalar(-10.0_f, 10.0_f);
        const Float z = scene.next_scalar(-10.0_f, 10.0_f);
        const Float radius = scene.next_scalar(0.5_f, 2.0_f);
        spheres.emplace_back(Point3(x, y, z), radius, pt::MaterialRef{});
    }
    const auto clouds = [&spheres]() {
        std::vector<ConstantMedium> field;
        for (std::size_t i = 0; i < spheres.size(); ++i) {
            // Densities from 0.2 to 2, a fixed function of the index so that both builds agree.
            const Float density = 0.2_f + 1.8_f * static_cast<Float>(i % 7) / 6.0_f;
            field.emplace_back(top_level_of({&spheres[i]}), density, pt::MaterialRef{});
        }
        return field;
    };
    const Media media(clouds());
    const std::vector<ConstantMedium> alone = clouds();

    Sampler rays = make_sampler(607);
    int scattered = 0;
    for (std::uint64_t query = 0; query < 4000; ++query) {
        const Float ox = rays.next_scalar(-12.0_f, 12.0_f);
        const Float oy = rays.next_scalar(-12.0_f, 12.0_f);
        const Float oz = rays.next_scalar(-12.0_f, 12.0_f);
        const Float dx = rays.next_scalar(-1.0_f, 1.0_f);
        const Float dy = rays.next_scalar(-1.0_f, 1.0_f);
        const Float dz = rays.next_scalar(-1.0_f, 1.0_f);
        const Float end = rays.next_scalar(5.0_f, 30.0_f); // Often short of the far clouds: the segment's end culls too
        const Ray r(Point3(ox, oy, oz), Vec3(dx, dy, dz));
        const Interval segment(0.0_f, end);

        Sampler path = make_sampler(3000 + query);
        Sampler reference = make_sampler(3000 + query);
        const std::optional<MediumEvent> expected = nearest_by_definition(alone, r, segment, reference.next_uint32());

        CAPTURE(query);
        const std::optional<MediumEvent> actual = media.nearest_scattering(r, segment, path);
        REQUIRE(actual.has_value() == expected.has_value());
        if (!expected) continue;
        REQUIRE(same_bits(actual->t, expected->t));
        REQUIRE(actual->medium == expected->medium);
        ++scattered;
    }
    // Neither all nor none: a field the rays never entered, or always scattered in at once, would test little.
    REQUIRE(scattered > 400);
    REQUIRE(scattered < 3600);
}

TEST_CASE("a medium whose boundary holds nothing keeps its id when it is left out", "[geometry][media]") {
    // The empty one comes first, so that a walk numbering what it visits rather than the ids would
    // name the cloud 0, and a fill would then reach the empty medium instead of the cloud.
    const Sphere cloud{Point3(0, 0, 5), 1.0_f, pt::MaterialRef{}};
    std::vector<ConstantMedium> media_list;
    media_list.emplace_back(pt::TopLevelBvh{}, 1.0_f, pt::MaterialRef{});
    media_list.emplace_back(top_level_of({&cloud}), 1000.0_f, pt::MaterialRef{});
    const Media media(std::move(media_list));

    Sampler sampler = make_sampler(608);
    const std::optional<MediumEvent> event = media.nearest_scattering(forward, visible, sampler);
    REQUIRE(event);
    REQUIRE(event->medium == 1);
}

TEST_CASE("a ray that is not finite finds no medium in the slots a packet leaves empty", "[geometry][media]") {
    constexpr Float nan = std::numeric_limits<Float>::quiet_NaN();
    const Sphere cloud{Point3(0, 0, 5), 1.0_f, pt::MaterialRef{}};

    // Every slab distance of these rays is NaN, which the conservative box test keeps: they are let into every slot,
    // the empty ones included, and a slot past the last medium must not be taken for one.
    const std::array<Ray, 2> rays{Ray(Point3(nan, nan, nan), Vec3(0, 0, 1)), Ray(Point3(0, 0, 0), Vec3(nan, nan, nan))};

    // One medium to five: a first packet at every fill, and a second that holds a single one.
    for (int count = 1; count <= 5; ++count) {
        std::vector<ConstantMedium> clouds;
        clouds.reserve(static_cast<std::size_t>(count));
        for (int i = 0; i < count; ++i)
            clouds.emplace_back(top_level_of({&cloud}), 1.0_f, pt::MaterialRef{});
        const Media media(std::move(clouds));

        for (const Ray& r : rays) {
            CAPTURE(count);
            Sampler sampler = make_sampler(609);
            REQUIRE_FALSE(media.nearest_scattering(r, visible, sampler));
        }
    }
}
