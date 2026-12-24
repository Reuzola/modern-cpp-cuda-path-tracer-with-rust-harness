#pragma once
#include "pt/geometry/box_packet.hpp"
#include "pt/geometry/constant_medium.hpp"
#include "pt/math/interval.hpp"
#include "pt/math/scalar.hpp"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace pt {

class Sampler;
struct HitRecord;

// A scattering event one of the media found, before anything is derived from it: where along the ray, and
// which medium. Enough to fill the record later, as a SurfaceHit is for a surface.
struct MediumEvent {
    Float t{};
    std::uint32_t medium{}; // The medium's id: its position among the media the set was built from
};

// The scene's participating media, asked as one: which of them, if any, scatters a ray first within a
// segment. Built once from every medium, in the order given; that order is each medium's id, and
// the order media are visited in has no say in the answer.
class Media {
public:
    // No media: every query finds nothing.
    Media() = default;

    // Keeps every medium under its id; one whose boundary holds nothing can never scatter, and is never visited.
    explicit Media(std::vector<ConstantMedium> media);

    [[nodiscard]] bool empty() const noexcept { return media_.empty(); }

    [[nodiscard]] std::size_t size() const noexcept { return media_.size(); }

    // The nearest scattering event inside ray_t, or nothing when every medium lets the ray through. Takes one
    // draw from `sampler` whenever there are media, crossed or not, and gives each medium a stream of its own
    // seeded by that draw and its id: the answer is the nearest of the media's own answers, the lower id on a
    // tie, and so does not depend on the order they are asked in. Fills no record: a caller that bounded ray_t
    // by the nearest surface fills whichever of the two wins.
    [[nodiscard]] std::optional<MediumEvent> nearest_scattering(const Ray& r, const Interval& ray_t, Sampler& sampler) const {
        // A scene without media spends nothing on them: not the key, not even a call.
        if (media_.empty()) return std::nullopt;
        return walk(r, ray_t, sampler);
    }

    // Writes the record of an event nearest_scattering() returned for the same ray.
    void fill(const MediumEvent& event, const Ray& r, HitRecord& rec) const noexcept;

private:
    // Four floats fill one vector register on every instruction set, so the walk needs no kernels of its own.
    static constexpr std::size_t packet_width = 4;

    std::vector<ConstantMedium> media_; // Indexed by id
    std::vector<std::uint32_t> live_;   // Ids of the media whose boundary holds anything, ascending

    // Slot s of packet p bounds medium live_[p * packet_width + s]. The last packet may have empty slots.
    std::vector<BoxPacket<packet_width>> boxes_;

    // The query once there are media. Out of line so that the test above is all a scene without them pays per segment.
    [[nodiscard]] std::optional<MediumEvent> walk(const Ray& r, const Interval& ray_t, Sampler& sampler) const;
};

} // namespace pt
