#pragma once
#include "pt/io/png_writer.hpp"
#include "pt/math/color.hpp"
#include "pt/math/scalar.hpp"
#include "pt/render/film.hpp"
#include <filesystem>
#include <stdexcept>

namespace pt_test {

/// Writes a 2x2 PNG into dir and returns its path: red and green across the top
/// row, blue and white across the bottom. Lookups at the quadrant centres - u and
/// v at 0.25 or 0.75 - tell every coordinate mix-up apart. Only byte extremes are
/// written, so the decoder's transfer function moves them by a rounding at most.
[[nodiscard]] inline std::filesystem::path write_quadrant_image(const std::filesystem::path& dir) {
    using pt::operator""_f;

    pt::Film film(2, 2);
    film.set_pixel(0, 0, pt::Color(0.999_f, 0.0_f, 0.0_f));
    film.set_pixel(1, 0, pt::Color(0.0_f, 0.999_f, 0.0_f));
    film.set_pixel(0, 1, pt::Color(0.0_f, 0.0_f, 0.999_f));
    film.set_pixel(1, 1, pt::Color(0.999_f, 0.999_f, 0.999_f));

    const std::filesystem::path path = dir / "quadrants.png";
    if (!pt::PngWriter{}.write(film, path)) throw std::runtime_error("could not write " + path.string());
    return path;
}

} // namespace pt_test
