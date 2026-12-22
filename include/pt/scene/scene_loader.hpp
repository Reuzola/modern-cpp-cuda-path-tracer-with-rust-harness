#pragma once
#include "pt/geometry/bvh.hpp"
#include "pt/scene/scene.hpp"
#include "pt/scene/scene_error.hpp" // IWYU pragma: export
#include "pt/util/isa.hpp"
#include <filesystem>

namespace pt {

/// Loads a scene from the specified file path.
/// Resolves `image.filename` relative to the parent directory of `path`.
/// Every tree is built with bvh_settings: how to build is the renderer's choice, never the file's.
/// Queries run on the kernels built for isa, which this CPU must support.
/// @throws SceneError If loading or parsing fails.
[[nodiscard]] Scene load_scene(const std::filesystem::path& path, const BvhBuildSettings& bvh_settings = {}, Isa isa = best_isa());

} // namespace pt
