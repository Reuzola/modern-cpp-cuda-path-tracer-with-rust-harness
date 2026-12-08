#include "pt/render/renderer.hpp"
#include "pt/math/color.hpp"
#include "pt/math/sampler.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/vec3.hpp"
#include "pt/render/accumulator.hpp"
#include "pt/render/camera.hpp"
#include "pt/render/film.hpp"
#include "pt/render/integrator.hpp"
#include "pt/render/progress.hpp"
#include "pt/render/tile.hpp"
#include "pt/scene/scene.hpp"
#include "pt/util/parallel_for.hpp"
#include "pt/util/thread_pool.hpp"
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stop_token>

namespace pt {

namespace {

[[nodiscard]] Vec3 sample_square_stratified(int s_i, int s_j, Float recip_sqrt_spp, Sampler& sampler) {
    const Float px = ((static_cast<Float>(s_i) + sampler.next_scalar()) * recip_sqrt_spp) - 0.5_f;
    const Float py = ((static_cast<Float>(s_j) + sampler.next_scalar()) * recip_sqrt_spp) - 0.5_f;
    return Vec3(px, py, 0.0_f);
}

} // namespace

Renderer::Renderer(const Camera& camera, const Integrator& integrator, const RenderSettings& settings, ThreadPool& pool, int tile_size)
    : camera_(camera),
      integrator_(integrator),
      pool_(pool),
      image_width_(settings.image_width),
      image_height_(settings.image_height),
      sqrt_spp_(sqrt_spp_from(settings.samples_per_pixel)),
      recip_sqrt_spp_(1.0_f / static_cast<Float>(sqrt_spp_)),
      tiles_(make_tiles(image_width_, image_height_, tile_size)),
      seed_(settings.seed) {
    assert(image_width_ > 0 && image_height_ > 0);
    assert(sqrt_spp_ > 0);
    assert(tile_size > 0);
}

Film Renderer::render(const ProgressCallback& progress) const {
    Accumulator acc(image_width_, image_height_);

    const int total = samples_per_pixel();
    if (progress) progress(RenderProgress{0, total});

    for (int pass = 0; pass < total; ++pass) {
        render_pass(acc, pass);
        if (progress) progress(RenderProgress{pass + 1, total});
    }
    return acc.resolve();
}

void Renderer::render_pass(Accumulator& acc, int pass_index) const {
    [[maybe_unused]] const bool completed = render_pass(acc, pass_index, std::stop_token{});
    assert(completed);
}

bool Renderer::render_pass(Accumulator& acc, int pass_index, const std::stop_token& stop) const {
    // A thread that drew cheap tiles, or ran faster, takes more of them. The image does not
    // depend on who rendered what: samples are seeded by (pixel, pass), and each pixel is
    // written by one tile.
    parallel_for(pool_, tiles_.size(), [this, &acc, pass_index](std::size_t i) { render_tile(acc, tiles_[i], pass_index); }, stop);
    if (stop.stop_requested()) return false;
    acc.end_pass();
    return true;
}

int Renderer::thread_count() const noexcept {
    return static_cast<int>(pool_.worker_count() + 1);
}

void Renderer::set_samples_per_pixel(int spp) {
    assert(spp > 0);
    sqrt_spp_ = sqrt_spp_from(spp);
    recip_sqrt_spp_ = 1.0_f / static_cast<Float>(sqrt_spp_);
}

Color Renderer::render_sample(int x, int y, int pass_index) const {
    assert(pass_index >= 0 && pass_index < samples_per_pixel());
    const std::uint64_t pixel_index = static_cast<std::uint64_t>(y) * static_cast<std::uint64_t>(image_width_) + static_cast<std::uint64_t>(x);

    const int s_i = pass_index % sqrt_spp_;
    const int s_j = pass_index / sqrt_spp_;

    Sampler sampler(sampler_seed(seed_, pixel_index, static_cast<std::uint64_t>(pass_index)));
    const Vec3 offset = sample_square_stratified(s_i, s_j, recip_sqrt_spp_, sampler);

    // Built straight into the parameter. The virtual call still passes the ray through memory, written in pieces
    // narrower than the loads that copy it, so each call pays a blocked store forward: the cure is a vector layout
    // those loads can forward from, not a change at this call site.
    return integrator_.radiance(camera_.generate_ray(x, y, offset, sampler), sampler);
}

void Renderer::render_tile(Accumulator& acc, const Tile& tile, int pass_index) const {
    for (int y = tile.y0; y < tile.y1; y++) {
        for (int x = tile.x0; x < tile.x1; x++) {
            acc.add_sample(x, y, render_sample(x, y, pass_index));
        }
    }
}

int Renderer::sqrt_spp_from(int samples_per_pixel) noexcept {
    return static_cast<int>(std::sqrt(static_cast<Float>(samples_per_pixel)));
}

} // namespace pt
