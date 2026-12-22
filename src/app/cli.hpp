#pragma once
#include "pt/geometry/bvh.hpp"
#include "pt/io/image_format.hpp"
#include "pt/util/isa.hpp"
#include "pt/util/log.hpp"
#include <cstdint>
#include <filesystem>
#include <optional>
#include <variant>

namespace pt {

class Scene;

struct CliOptions { // CLI options with default values
    std::filesystem::path scene;
    std::filesystem::path output{"out/image.png"};
    ImageFormat format{ImageFormat::png};
    LogLevel log_level{LogLevel::info};
    std::optional<int> width;
    std::optional<int> height;
    std::optional<int> samples_per_pixel;
    std::optional<int> max_depth;
    std::optional<std::uint64_t> seed;
    bool benchmark{false};
    std::optional<int> threads; // Unset: hardware default. -1: all but one.
    std::optional<Isa> isa;     // Unset: the best this CPU supports
    int bench_runs{3};
    BvhBuildSettings bvh{}; // Engine defaults; each --bvh-* flag overrides one field
};

[[nodiscard]] std::variant<CliOptions, int> parse_command_line(int argc, char** argv);

void apply_overrides(Scene& scene, const CliOptions& opts);

[[nodiscard]] int resolve_thread_count(std::optional<int> requested) noexcept;

} // namespace pt
