#include "pt/scene/scene_loader.hpp"
#include "pt/core/sampleable.hpp"
#include "pt/geometry/box.hpp"
#include "pt/geometry/bvh.hpp"
#include "pt/geometry/constant_medium.hpp"
#include "pt/geometry/level.hpp"
#include "pt/geometry/mesh.hpp"
#include "pt/geometry/quad.hpp"
#include "pt/geometry/scene_graph.hpp"
#include "pt/geometry/sphere.hpp"
#include "pt/materials/dielectric.hpp"
#include "pt/materials/diffuse_light.hpp"
#include "pt/materials/isotropic.hpp"
#include "pt/materials/lambertian.hpp"
#include "pt/materials/material.hpp"
#include "pt/materials/material_ref.hpp"
#include "pt/materials/metal.hpp"
#include "pt/math/color.hpp"
#include "pt/math/sampler.hpp"
#include "pt/math/scalar.hpp"
#include "pt/math/transform.hpp"
#include "pt/math/vec3.hpp"
#include "pt/post/tonemap.hpp"
#include "pt/scene/obj_loader.hpp"
#include "pt/scene/scene.hpp"
#include "pt/scene/scene_error.hpp"
#include "pt/textures/checker_texture.hpp"
#include "pt/textures/image_texture.hpp"
#include "pt/textures/noise_texture.hpp"
#include "pt/textures/solid_color.hpp"
#include "pt/textures/texture_ref.hpp"
#include "pt/util/isa.hpp"
#include "pt/util/overloaded.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace pt {

using Json = nlohmann::json;

namespace {

struct LoadContext {
    Scene& scene;
    std::filesystem::path base_dir;
    std::map<std::string, TextureRef> textures;
    std::map<std::string, MaterialRef> materials;
    std::map<std::string, SceneNode> objects; // Named objects, as nodes any number of parents may hold

    // Keyed by resolved path and material, so the same OBJ under the same material is read and
    // triangulated once. Every placement then holds the same node, which is what lets them share one tree.
    std::map<std::pair<std::string, MaterialRef>, const Mesh*> meshes;
};

template <typename Value>
[[nodiscard]] std::string available_names(const std::map<std::string, Value>& table) {
    std::string names;
    for (const auto& entry : table) {
        if (!names.empty()) names += ", ";
        names += entry.first;
    }
    return names.empty() ? std::string("<none>") : names;
}

[[nodiscard]] const Json& field(const Json& obj, std::string_view key) {
    if (!obj.is_object()) throw SceneError(std::format("Expected JSON object, got {}", obj.type_name()));

    const auto it = obj.find(key);
    if (it == obj.end()) throw SceneError(std::format("Missing required field '{}'", key));

    return it.value();
}

[[nodiscard]] Float read_number(const Json& v) {
    if (!v.is_number()) throw SceneError(std::format("Expected number, got {}", v.type_name()));
    return static_cast<Float>(v.get<double>());
}

[[nodiscard]] int read_int(const Json& v) {
    if (!v.is_number_integer()) throw SceneError(std::format("Expected integer, got {}", v.type_name()));

    const auto val = v.get<std::int64_t>();
    if (!std::in_range<int>(val)) throw SceneError(std::format("Integer {} is out of range for int", val));

    return static_cast<int>(val);
}

[[nodiscard]] std::uint64_t read_seed(const Json& v) {
    if (!v.is_number_unsigned()) throw SceneError(std::format("Expected non-negative integer, got {}", v.type_name()));
    return v.get<std::uint64_t>();
}

[[nodiscard]] const std::string& read_string(const Json& v) {
    if (!v.is_string()) throw SceneError(std::format("Expected string, got {}", v.type_name()));
    return v.get_ref<const std::string&>();
}

[[nodiscard]] Vec3 read_vec3(const Json& v) {
    if (!v.is_array()) throw SceneError(std::format("Expected 3-element array, got {}", v.type_name()));
    if (v.size() != 3) throw SceneError(std::format("Expected 3-element array, got {} elements", v.size()));

    return Vec3(read_number(v.at(0)), read_number(v.at(1)), read_number(v.at(2)));
}

[[nodiscard]] Color read_color(const Json& v) {
    if (!v.is_array()) throw SceneError(std::format("Expected 3-element array, got {}", v.type_name()));
    if (v.size() != 3) throw SceneError(std::format("Expected 3-element array, got {} elements", v.size()));

    const Float r = read_number(v.at(0));
    const Float g = read_number(v.at(1));
    const Float b = read_number(v.at(2));
    if (r < 0 || g < 0 || b < 0)
        throw SceneError(std::format("Colour components must be non-negative, got [{}, {}, {}]", r, g, b));

    return Color(r, g, b);
}

[[nodiscard]] TextureRef texture_at(const Json& j, LoadContext& ctx, std::string_view key);

[[nodiscard]] TextureRef build_texture(const Json& j, LoadContext& ctx) {
    const std::string& type = read_string(field(j, "type"));

    if (type == "solid_color") {
        const Color albedo = read_color(field(j, "albedo"));
        return ctx.scene.create_texture<SolidColor>(albedo);
    }

    if (type == "checker") {
        const Float scale = read_number(field(j, "scale"));
        if (scale <= 0) throw SceneError(std::format("Field 'scale' must be positive, got {}", scale));

        const TextureRef even = texture_at(j, ctx, "even");
        const TextureRef odd = texture_at(j, ctx, "odd");
        return ctx.scene.create_texture<CheckerTexture>(scale, even, odd);
    }

    if (type == "noise") {
        const Float scale = read_number(field(j, "scale"));
        if (scale <= 0) throw SceneError(std::format("Field 'scale' must be positive, got {}", scale));

        const std::uint64_t seed = j.contains("seed") ? read_seed(j.at("seed")) : 0;
        Sampler sampler(sampler_seed(seed, 0, 0));
        return ctx.scene.create_texture<NoiseTexture>(scale, sampler);
    }

    if (type == "image") {
        const std::string& filename = read_string(field(j, "filename"));
        if (filename.empty()) throw SceneError("Field 'filename' must not be empty");

        // If filename is absolute, operator/ automatically ignores base_dir (intended behavior).
        const std::filesystem::path resolved = ctx.base_dir / filename;
        return ctx.scene.create_texture<ImageTexture>(resolved.string());
    }

    throw SceneError(std::format("Unknown texture type '{}'", type));
}

[[nodiscard]] TextureRef texture_at(const Json& j, LoadContext& ctx, std::string_view key) {
    const Json& child = field(j, key);

    try {
        return build_texture(child, ctx);
    } catch (SceneError& e) {
        e.prepend(std::format("/{}", key));
        throw;
    }
}

[[nodiscard]] TextureRef find_texture(const LoadContext& ctx, const Json& j) {
    const std::string& name = read_string(field(j, "texture"));

    const auto it = ctx.textures.find(name);
    if (it == ctx.textures.end())
        throw SceneError(std::format("Undefined texture '{}'. Defined textures: {}", name, available_names(ctx.textures)));
    return it->second;
}

[[nodiscard]] MaterialRef find_material(const LoadContext& ctx, const Json& j, std::string_view key) {
    const std::string& name = read_string(field(j, key));

    const auto it = ctx.materials.find(name);
    if (it == ctx.materials.end())
        throw SceneError(std::format("Undefined material '{}'. Defined materials: {}", name, available_names(ctx.materials)));
    return it->second;
}

[[nodiscard]] SceneNode build_child(const Json& j, LoadContext& ctx);

[[nodiscard]] SceneNode child_at(const Json& j, LoadContext& ctx, std::string_view key) {
    const Json& child = field(j, key);

    try {
        return build_child(child, ctx);
    } catch (SceneError& e) {
        e.prepend(std::format("/{}", key));
        throw;
    }
}

[[nodiscard]] const Mesh* build_mesh(LoadContext& ctx, const std::filesystem::path& path, MaterialRef mat) {
    // load_obj reports its own failures as SceneError; the Mesh constructor
    // signals a broken invariant with invalid_argument, which is translated here
    // so that every scene-loading failure leaves this file as one error type.
    try {
        return ctx.scene.create_mesh(load_obj(path), mat);
    } catch (const std::invalid_argument& e) {
        throw SceneError(std::format("OBJ file '{}' produced invalid mesh data: {}", path.string(), e.what()));
    }
}

void build_medium(const Json& j, LoadContext& ctx) {
    if (j.contains("name"))
        throw SceneError("Object type 'constant_medium' cannot be named: media are not part of the object graph");

    const SceneNode boundary = child_at(j, ctx, "boundary");
    const Float density = read_number(field(j, "density"));
    if (density <= 0) throw SceneError(std::format("Field 'density' must be positive, got {}", density));
    const MaterialRef phase_function = find_material(ctx, j, "phase_function");

    ctx.scene.add_medium(boundary, density, phase_function);
}

[[nodiscard]] SceneNode build_object(const Json& j, LoadContext& ctx) {
    const std::string& type = read_string(field(j, "type"));
    SceneNode result;

    if (type == "sphere") {
        const Vec3 center = read_vec3(field(j, "center"));
        const Float radius = read_number(field(j, "radius"));
        if (radius <= 0) throw SceneError(std::format("Field 'radius' must be positive, got {}", radius));

        const MaterialRef mat = find_material(ctx, j, "material");
        if (j.contains("center_end")) {
            const Vec3 center_end = read_vec3(j.at("center_end"));
            result = ctx.scene.create_object<Sphere>(center, center_end, radius, mat);
        } else {
            result = ctx.scene.create_object<Sphere>(center, radius, mat);
        }
    } else if (type == "quad") {
        const Vec3 q = read_vec3(field(j, "q"));
        const Vec3 u = read_vec3(field(j, "u"));
        const Vec3 v = read_vec3(field(j, "v"));
        const MaterialRef mat = find_material(ctx, j, "material");

        result = ctx.scene.create_object<Quad>(q, u, v, mat);
    } else if (type == "box") {
        const Vec3 a = read_vec3(field(j, "a"));
        const Vec3 b = read_vec3(field(j, "b"));
        const MaterialRef mat = find_material(ctx, j, "material");

        result = box(ctx.scene.object_arena(), a, b, mat);
    } else if (type == "mesh") {
        const std::string& filename = read_string(field(j, "filename"));
        if (filename.empty()) throw SceneError("Field 'filename' must not be empty");

        const MaterialRef mat = find_material(ctx, j, "material");
        const std::filesystem::path resolved = ctx.base_dir / filename;

        std::error_code ec;
        const std::filesystem::path canonical = std::filesystem::weakly_canonical(resolved, ec);
        const std::string key_path = (ec ? resolved.lexically_normal() : canonical).string();

        const auto key = std::pair{key_path, mat};
        // A cache hit yields the same node the first placement got: the scene graph is
        // a DAG, so one subtree can sit under any number of parents.
        const auto it = ctx.meshes.find(key);
        if (it != ctx.meshes.end()) {
            result = it->second;
        } else {
            const Mesh* mesh = build_mesh(ctx, resolved, mat);
            ctx.meshes.emplace(key, mesh);
            result = mesh;
        }
    } else if (type == "group") {
        const Json& children = field(j, "children");
        if (!children.is_array() || children.empty()) throw SceneError("Field 'children' must be a non-empty array");

        std::vector<SceneNode> nodes;
        nodes.reserve(children.size());
        std::size_t index = 0;
        for (const auto& element : children) {
            try {
                nodes.push_back(build_child(element, ctx));
            } catch (SceneError& e) {
                e.prepend(std::format("/children/{}", index));
                throw;
            }
            ++index;
        }

        // Which trees the children end up in is decided when the world is built: acceleration is the
        // renderer's decision, not the scene author's, so the format does not name it.
        result = ctx.scene.graph().add_group(std::move(nodes));
    } else if (type == "transform") {
        const SceneNode child = child_at(j, ctx, "object");
        const Vec3 offset = j.contains("translate") ? read_vec3(j.at("translate")) : Vec3(0, 0, 0);
        const Vec3 rotation = j.contains("rotate") ? read_vec3(j.at("rotate")) : Vec3(0, 0, 0);
        const Vec3 scale = j.contains("scale") ? read_vec3(j.at("scale")) : Vec3(1, 1, 1);

        if (scale.x() == 0 || scale.y() == 0 || scale.z() == 0)
            throw SceneError(std::format("Field 'scale' components must be non-zero, got [{}, {}, {}]", scale.x(), scale.y(), scale.z()));

        // Read right to left: scale first, then X, Y, Z rotation, then translation.
        // This is the order docs/scene-format.md states and every DCC tool applies.
        const Transform transform = Transform::translation(offset) *
                                    Transform::rotation_z(rotation.z()) *
                                    Transform::rotation_y(rotation.y()) *
                                    Transform::rotation_x(rotation.x()) *
                                    Transform::scaling(scale);

        result = ctx.scene.graph().add_transform(transform, child);
    } else if (type == "constant_medium") {
        throw SceneError("Object type 'constant_medium' may only appear as a top-level entry in 'objects'");
    } else {
        throw SceneError(std::format("Unknown object type '{}'", type));
    }

    if (j.contains("name")) ctx.objects[read_string(j.at("name"))] = result;
    return result;
}

[[nodiscard]] SceneNode build_child(const Json& j, LoadContext& ctx) {
    if (j.is_string()) {
        const std::string& name = read_string(j);

        const auto it = ctx.objects.find(name);
        if (it == ctx.objects.end())
            throw SceneError(std::format("Undefined object '{}'. Defined objects: {}", name, available_names(ctx.objects)));
        return it->second;
    }

    if (j.is_object()) return build_object(j, ctx);

    throw SceneError("Child node must be either a string or a JSON object");
}

void parse_textures(const Json& doc, LoadContext& ctx) {
    // Optional; an absent block means no textures at all.
    if (!doc.contains("textures")) return;

    const Json& textures = doc.at("textures");
    if (!textures.is_object()) throw SceneError("Field 'textures' must be a JSON object");

    for (const auto& [name, value] : textures.items()) {
        try {
            ctx.textures[name] = build_texture(value, ctx);
        } catch (SceneError& e) {
            e.prepend(std::format("/textures/{}", name));
            throw;
        }
    }
}

void parse_materials(const Json& doc, LoadContext& ctx) {
    const Json& materials = field(doc, "materials");
    if (!materials.is_object()) throw SceneError("Field 'materials' must be a JSON object");

    for (const auto& [name, value] : materials.items()) {
        try {
            const std::string& type = read_string(field(value, "type"));
            MaterialRef material{};

            if (type == "lambertian") {
                material = ctx.scene.create_material<Lambertian>(find_texture(ctx, value));
            } else if (type == "diffuse_light") {
                material = ctx.scene.create_material<DiffuseLight>(find_texture(ctx, value));
            } else if (type == "isotropic") {
                material = ctx.scene.create_material<Isotropic>(find_texture(ctx, value));
            } else if (type == "metal") {
                const Color albedo = read_color(field(value, "albedo"));
                const Float fuzz = value.contains("fuzz") ? read_number(value.at("fuzz")) : 0.0_f;

                if (fuzz < 0 || fuzz > 1)
                    throw SceneError(std::format("Field 'fuzz' must be within [0, 1], got {}", fuzz));

                material = ctx.scene.create_material<Metal>(albedo, fuzz);
            } else if (type == "dielectric") {
                const Float refraction_index = read_number(field(value, "refraction_index"));

                if (refraction_index <= 0)
                    throw SceneError(std::format("Field 'refraction_index' must be positive, got {}", refraction_index));

                material = ctx.scene.create_material<Dielectric>(refraction_index);
            } else {
                throw SceneError(std::format("Unknown material type '{}'", type));
            }

            ctx.materials[name] = material;
        } catch (SceneError& e) {
            e.prepend(std::format("/materials/{}", name));
            throw;
        }
    }
}

void parse_objects(const Json& doc, LoadContext& ctx) {
    const Json& objects = field(doc, "objects");
    if (!objects.is_array() || objects.empty()) throw SceneError("Field 'objects' must be a non-empty array");

    std::size_t index = 0;
    for (const auto& element : objects) {
        try {
            if (!element.is_object()) throw SceneError("Top-level entries in 'objects' must be definitions, not names");

            // Media are sampled by the integrator, not intersected as geometry, so they never enter the object graph.
            const std::string& type = read_string(field(element, "type"));
            if (type == "constant_medium")
                build_medium(element, ctx);
            else
                ctx.scene.add_object(build_object(element, ctx));
        } catch (SceneError& e) {
            e.prepend(std::format("/objects/{}", index));
            throw;
        }
        ++index;
    }
}

// The spheres and quads a level holds as themselves, seen through the interface light sampling aims at.
[[nodiscard]] std::vector<const Sampleable*> sampleables_in(const PlannedLevel& level) {
    std::vector<const Sampleable*> sampleables;
    for (const LevelItem& item : level.items) {
        // clang-format off
        std::visit(Overloaded{
            [&](const Sphere* sphere) { sampleables.push_back(sphere); },
            [&](const Quad* quad)     { sampleables.push_back(quad); },
            [](const auto&)          {},
        }, item);
        // clang-format on
    }

    return sampleables;
}

void parse_importance_targets(const Json& doc, LoadContext& ctx) {
    // Optional; an absent list disables direct light sampling entirely.
    if (!doc.contains("importance_targets")) return;

    const Json& targets = doc.at("importance_targets");
    if (!targets.is_array()) throw SceneError("Field 'importance_targets' must be an array");

    const std::vector<const Sampleable*> world_space = sampleables_in(ctx.scene.plan().top);

    std::size_t index = 0;
    for (const auto& element : targets) {
        try {
            const std::string& name = read_string(element);

            const auto it = ctx.objects.find(name);
            if (it == ctx.objects.end())
                throw SceneError(std::format("Undefined object '{}'. Defined objects: {}", name, available_names(ctx.objects)));

            // Only a sphere or a quad named for itself is sampleable: a box, a mesh, a group or a transform is not.
            // clang-format off
            const Sampleable* target = std::visit(Overloaded{
                [](const Sphere* sphere) -> const Sampleable* { return sphere; },
                [](const Quad* quad)     -> const Sampleable* { return quad; },
                [](const auto&)          -> const Sampleable* { return nullptr; },
            }, it->second);
            // clang-format on

            if (target == nullptr)
                throw SceneError(std::format("Object '{}' is not sampleable: only spheres and quads can be importance targets", name));

            if (std::ranges::find(world_space, target) == world_space.end())
                throw SceneError(std::format("Object '{}' is not placed in world space: an importance target must be part of the world, outside every transform, at least once", name));

            ctx.scene.add_importance_target(target);
        } catch (SceneError& e) {
            e.prepend(std::format("/importance_targets/{}", index));
            throw;
        }
        ++index;
    }
}

void parse_camera(const Json& doc, LoadContext& ctx) {
    const Json& camera = field(doc, "camera");
    if (!camera.is_object()) throw SceneError("Field 'camera' must be a JSON object");

    try {
        const Vec3 lookfrom = read_vec3(field(camera, "lookfrom"));
        const Vec3 lookat = read_vec3(field(camera, "lookat"));
        const Vec3 vup = camera.contains("vup") ? read_vec3(camera.at("vup")) : Vec3(0, 1, 0);

        const Float vfov = read_number(field(camera, "vfov"));
        if (vfov <= 0 || vfov >= 180) throw SceneError(std::format("Field 'vfov' must be within (0, 180) degrees, got {}", vfov));

        Float defocus_angle = 0.0_f;
        if (camera.contains("defocus_angle")) {
            defocus_angle = read_number(camera.at("defocus_angle"));
            if (defocus_angle < 0) throw SceneError(std::format("Field 'defocus_angle' must be non-negative, got {}", defocus_angle));
        }

        Float focus_dist = 10.0_f;
        if (camera.contains("focus_dist")) {
            focus_dist = read_number(camera.at("focus_dist"));
            if (focus_dist <= 0) throw SceneError(std::format("Field 'focus_dist' must be positive, got {}", focus_dist));
        }

        ctx.scene.camera.lookfrom = lookfrom;
        ctx.scene.camera.lookat = lookat;
        ctx.scene.camera.vup = vup;
        ctx.scene.camera.vfov = vfov;
        ctx.scene.camera.defocus_angle = defocus_angle;
        ctx.scene.camera.focus_dist = focus_dist;
    } catch (SceneError& e) {
        e.prepend("/camera");
        throw;
    }
}

void parse_render(const Json& doc, LoadContext& ctx) {
    const Json& render = field(doc, "render");
    if (!render.is_object()) throw SceneError("Field 'render' must be a JSON object");

    try {
        const int width = read_int(field(render, "width"));
        if (width <= 0) throw SceneError(std::format("Field 'width' must be positive, got {}", width));

        const int height = read_int(field(render, "height"));
        if (height <= 0) throw SceneError(std::format("Field 'height' must be positive, got {}", height));

        const int spp = read_int(field(render, "samples_per_pixel"));
        if (spp <= 0) throw SceneError(std::format("Field 'samples_per_pixel' must be positive, got {}", spp));

        const int max_depth = read_int(field(render, "max_depth"));
        if (max_depth <= 0) throw SceneError(std::format("Field 'max_depth' must be positive, got {}", max_depth));

        const Color background = read_color(field(render, "background"));

        std::uint64_t seed = 0;
        if (render.contains("seed")) seed = read_seed(render.at("seed"));

        // Defaults are already {exposure = 1, operator = none}, which is the identity.
        ToneMapSettings settings{};
        if (render.contains("tone_map")) {
            const Json& tm = render.at("tone_map");

            try {
                if (!tm.is_object()) throw SceneError("Field 'tone_map' must be a JSON object");

                if (tm.contains("exposure")) {
                    const Float exposure = read_number(tm.at("exposure"));
                    if (exposure <= 0) throw SceneError(std::format("Field 'exposure' must be positive, got {}", exposure));
                    settings.exposure = exposure;
                }

                if (tm.contains("operator")) {
                    const std::string& op_name = read_string(tm.at("operator"));

                    if (op_name == "none")
                        settings.op = ToneMapOperator::none;
                    else if (op_name == "reinhard")
                        settings.op = ToneMapOperator::reinhard;
                    else if (op_name == "aces")
                        settings.op = ToneMapOperator::aces;
                    else
                        throw SceneError(std::format("Unknown tone map operator '{}'. Valid operators: none, reinhard, aces", op_name));
                }
            } catch (SceneError& e) {
                e.prepend("/tone_map");
                throw;
            }
        }

        ctx.scene.render.image_width = width;
        ctx.scene.render.image_height = height;
        ctx.scene.render.samples_per_pixel = spp;
        ctx.scene.render.max_depth = max_depth;
        ctx.scene.render.background = background;
        ctx.scene.render.seed = seed;
        ctx.scene.render.tone_map = settings;
    } catch (SceneError& e) {
        e.prepend("/render");
        throw;
    }
}

} // namespace

Scene load_scene(const std::filesystem::path& path, const BvhBuildSettings& bvh_settings, Isa isa) {
    std::ifstream stream(path);
    if (!stream.is_open()) throw SceneError(std::format("Cannot open scene file '{}'", path.string()));

    Json parsed;
    try {
        parsed = Json::parse(stream);
    } catch (const Json::parse_error& e) {
        throw SceneError(std::format("Cannot parse scene file '{}': {}", path.string(), e.what()));
    }

    if (!parsed.is_object()) throw SceneError(std::format("Root JSON value must be an object, got {}", parsed.type_name()));

    const Json& version = field(parsed, "version");
    if (!version.is_number_integer() || version.get<std::int64_t>() != 2)
        throw SceneError(std::format("Unsupported scene version: expected 2, got {}", version.dump()));

    Scene scene;
    LoadContext ctx{scene, path.parent_path(), {}, {}, {}, {}};

    // Safety net: every at() and get<>() below is guarded by a preceding type
    // check, so nothing should reach this handler today. It exists so that a
    // future unguarded access surfaces as a SceneError instead of terminating,
    // which is what keeps the nlohmann dependency PRIVATE at run time too.
    try {
        parse_camera(parsed, ctx);
        parse_render(parsed, ctx);
        parse_textures(parsed, ctx);
        parse_materials(parsed, ctx);
        parse_objects(parsed, ctx);
        parse_importance_targets(parsed, ctx);
    } catch (const Json::exception& e) {
        throw SceneError(std::format("Cannot read scene file '{}': {}", path.string(), e.what()));
    }

    scene.build_bvh(bvh_settings, isa);

    return scene;
}

} // namespace pt
