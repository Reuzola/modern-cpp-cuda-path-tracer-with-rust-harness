#include "pt/geometry/media.hpp"
#include "pt/core/hit_record.hpp"
#include "pt/geometry/box_kernels.hpp"
#include "pt/geometry/constant_medium.hpp"
#include "pt/math/interval.hpp"
#include "pt/math/ray.hpp"
#include "pt/math/sampler.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include "pt/util/stats.hpp"
#include <array>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

namespace pt {

Media::Media(std::vector<ConstantMedium> media) : media_(std::move(media)) {
    assert(media_.size() <= std::numeric_limits<std::uint32_t>::max());

    live_.reserve(media_.size());
    boxes_.reserve((media_.size() + packet_width - 1) / packet_width);

    // A boundary that holds nothing has no box, and its medium can never scatter: it is left out of the walk.
    for (std::uint32_t id = 0; id < media_.size(); ++id) {
        if (media_[id].empty()) continue;

        const std::size_t slot = live_.size() % packet_width;
        if (slot == 0) boxes_.emplace_back();
        boxes_.back().set(slot, media_[id].bounding_box());
        live_.push_back(id);
    }
}

void Media::fill(const MediumEvent& event, const Ray& r, HitRecord& rec) const noexcept {
    assert(event.medium < media_.size());
    media_[event.medium].fill(r, event.t, rec);
}

std::optional<MediumEvent> Media::walk(const Ray& r, const Interval& ray_t, Sampler& sampler) const {
    assert(!media_.empty());

    // One key per segment, drawn whether any medium lies on it or not: what each medium draws then depends on
    // the key and its id alone, never on which media were asked before it.
    const std::uint32_t key = sampler.next_uint32();

    // One reciprocal for every box below: the media share the ray.
    const Vec3 inv_dir(1.0_f / r.direction().x(), 1.0_f / r.direction().y(), 1.0_f / r.direction().z());
    Float limit = ray_t.max;
    std::optional<MediumEvent> nearest;
    const VectorBoxTest<packet_width> box_test(r.origin(), inv_dir);

    // Each medium's box is tested against the segment still open before any work on its boundary: a medium
    // the segment cannot reach, or that lies past the nearest event so far, costs its share of a packet's
    // test alone. Neither the order of the walk nor this culling changes the answer - a medium's distance
    // comes from its own stream whatever it is offered, and one whose event could tie is never culled, since
    // its box starts no later than its event. Ties are settled by id explicitly, so the walk may be
    // reordered, or become a tree, freely.
    for (std::size_t packet = 0; packet < boxes_.size(); ++packet) {
        // Every slot is tested, empty ones included, and counted as a node's are.
        count_node_tests(packet_width);

        std::array<Float, packet_width> t_enter; // NOLINT(cppcoreguidelines-pro-type-member-init): filled below
        std::uint32_t hits = box_test(boxes_[packet], Interval(ray_t.min, limit), t_enter);
        for (; hits != 0; hits &= hits - 1) {
            const std::size_t slot = static_cast<std::size_t>(std::countr_zero(hits));
            const std::size_t k = packet * packet_width + slot;

            // Past the last medium: an empty slot, which only a non-finite ray is let into.
            if (k >= live_.size()) break;
            // The packet was tested against the segment as it was: an event found since may end it before this box.
            if (t_enter[slot] > limit) continue;

            const std::uint32_t id = live_[k];
            Sampler stream(substream_seed(key, id));
            const std::optional<Float> t = media_[id].sample_distance(r, Interval(ray_t.min, limit), stream);
            if (t && (!nearest || *t < nearest->t || (*t == nearest->t && id < nearest->medium))) {
                nearest = MediumEvent{.t = *t, .medium = id};
                limit = *t;
            }
        }
    }

    return nearest;
}

} // namespace pt
