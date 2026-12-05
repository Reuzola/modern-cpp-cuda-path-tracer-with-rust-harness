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
    // A scene without media spends nothing on them, not even the key.
    if (media_.empty()) return std::nullopt;

    // One key per segment, drawn whether any medium lies on it or not: what each medium draws then depends on
    // the key and its id alone, never on which media were asked before it.
    const std::uint32_t key = sampler.next_uint32();

    Float t_limit = ray_t.max;
    std::optional<MediumEvent> nearest;

    // Each medium sees only the segment in front of the nearest event so far. That only spares work: its
    // distance comes from its own stream whatever it is offered, so the nearest of all is the same in any
    // order. A later medium must be strictly nearer, which hands a tie to the lower id.
    for (std::uint32_t id = 0; id < media_.size(); ++id) {
        Sampler stream(substream_seed(key, id));
        const std::optional<Float> t = media_[id].sample_distance(r, Interval(ray_t.min, t_limit), stream);
        if (t && (!nearest || *t < nearest->t)) {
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
