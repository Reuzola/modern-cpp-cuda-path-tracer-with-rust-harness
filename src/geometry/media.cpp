#include "pt/geometry/media.hpp"
#include "pt/core/hit_record.hpp"
#include "pt/geometry/constant_medium.hpp"
#include "pt/math/interval.hpp"
#include "pt/math/ray.hpp"
#include "pt/math/sampler.hpp"
#include "pt/math/scalar.hpp"
#include <cassert>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

namespace pt {

Media::Media(std::vector<ConstantMedium> media) noexcept : media_(std::move(media)) {
    assert(media_.size() <= std::numeric_limits<std::uint32_t>::max());
}

std::optional<MediumEvent> Media::nearest_scattering(const Ray& r, const Interval& ray_t, Sampler& sampler) const {
    Float t_limit = ray_t.max;
    std::optional<MediumEvent> nearest;

    // Each medium sees only the segment in front of the nearest event so far, so the last one to report is the nearest.
    for (std::uint32_t id = 0; id < media_.size(); ++id) {
        if (const std::optional<Float> t = media_[id].sample_distance(r, Interval(ray_t.min, t_limit), sampler)) {
            t_limit = *t;
            nearest = MediumEvent{.t = *t, .medium = id};
        }
    }

    return nearest;
}

void Media::fill(const MediumEvent& event, const Ray& r, HitRecord& rec) const noexcept {
    assert(event.medium < media_.size());
    media_[event.medium].fill(r, event.t, rec);
}

} // namespace pt
