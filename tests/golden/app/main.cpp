// aether-golden — golden-image render tests.
//
//   aether-golden --case <name> [--update] [--reference-dir D] [--output-dir D] [--no-mesh-shading]
//                 [shared app flags]
//   aether-golden --list
//
// Builds the case's scene with built-in meshes and runtime materials, renders it offscreen at a
// fixed 320x240 for kWarmupFrames frames (TAA, bloom and IBL settle deterministically: nothing
// in these scenes depends on wall-clock time), reads the final target back and compares it with
// <reference-dir>/<device class>/<case>.png (image_compare.h). --update (re)writes the reference.
// On a mismatch the actual image and a diff image are written to the output directory.
// --no-mesh-shading draws static meshes through the indexed indirect path instead of the
// meshlet task/mesh shaders (ADR-0010); both paths must match the same reference.
//
// Exit codes: 0 match / reference written, 1 mismatch or failure, 2 usage, 77 skipped (no
// reference recorded for this device class, or the case needs a feature the device lacks).
#include "aether/assets/mesh_processing.h"
#include "aether/core/log.h"
#include "aether/core/paths.h"
#include "aether/golden/image_compare.h"
#include "aether/assets/asset_traits.h"
#include "aether/assets/asset_types.h"
#include "aether/gameplay/application.h"
#include "aether/gameplay/components.h"
#include "aether/gameplay/procedural_mesh.h"
#include "aether/gameplay/render_bridge.h"
#include "aether/gameplay/terrain.h"
#include "aether/gameplay/terrain_edit.h"
#include "aether/renderer/renderer.h"
#include "aether/rhi/device.h"
#include "aether/rhi/device_ext.h"
#include "aether/scene/components.h"
#include "aether/scene/particle_presets.h"
#include "aether/scene/transform_utils.h"
#include "aether/scene/world.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <functional>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace aether;
using namespace aether::gameplay;

namespace {

constexpr u32 kWidth        = 320;
constexpr u32 kHeight       = 240;
constexpr u64 kWarmupFrames = 40;
constexpr int kExitSkip     = 77;

// ---- scene building helpers ---------------------------------------------------------------------

Quat yaw_pitch(f32 yaw_deg, f32 pitch_deg) {
    return glm::angleAxis(glm::radians(yaw_deg), Vec3(0, 1, 0)) * glm::angleAxis(glm::radians(pitch_deg), Vec3(1, 0, 0));
}

struct SceneBuilder {
    World&               w;
    RenderResourceCache& cache;

    AssetId material(const char* name, Vec3 color, f32 metallic, f32 roughness, Vec3 emissive = Vec3(0.0f),
                     f32 alpha = 1.0f) {
        assets::MaterialData m;
        m.name              = name;
        m.base_color_factor = Vec4(color, alpha);
        m.metallic_factor   = metallic;
        m.roughness_factor  = roughness;
        m.emissive_factor   = emissive;
        if (alpha < 1.0f) {
            m.alpha_mode = assets::AlphaMode::Blend;
        }
        const AssetId id = assets::make_asset_id("golden", name);
        cache.add_material(id, m);
        return id;
    }

    Entity mesh(const char* name, BuiltinMesh mesh, const AssetId& mat, Vec3 pos, Vec3 scale = Vec3(1.0f),
                Quat rot = Quat(1, 0, 0, 0)) {
        const Entity e = w.create(name);
        MeshRendererComponent mr;
        mr.mesh     = builtin_mesh_id(mesh);
        mr.material = mat;
        w.add<MeshRendererComponent>(e, mr);
        scene::set_local_position(w, e, pos);
        scene::set_local_rotation(w, e, rot);
        scene::set_local_scale(w, e, scale);
        return e;
    }

    void camera(Vec3 pos, f32 yaw, f32 pitch, f32 fov = 50.0f) {
        const Entity e = w.create("Camera");
        w.add<CameraComponent>(e, CameraComponent{ fov, 0.1f, 200.0f, true });
        scene::set_local_position(w, e, pos);
        scene::set_local_rotation(w, e, yaw_pitch(yaw, pitch));
    }

    void light(LightKind kind, Vec3 color, f32 intensity, Vec3 pos, Quat rot = Quat(1, 0, 0, 0), f32 range = 10.0f,
               bool shadows = false) {
        const Entity   e = w.create("Light");
        LightComponent l;
        l.kind         = kind;
        l.color        = color;
        l.intensity    = intensity;
        l.range        = range;
        l.cast_shadows = kind == LightKind::Directional || shadows;
        w.add<LightComponent>(e, l);
        scene::set_local_position(w, e, pos);
        scene::set_local_rotation(w, e, rot);
    }

    // ADR-0016: dynamic GI inside an axis-aligned box.
    void gi_volume(Vec3 centre, Vec3 size, f32 spacing) {
        const Entity e = w.create("GIVolume");
        gameplay::GIVolumeComponent v;
        v.probe_spacing = spacing;
        w.add<gameplay::GIVolumeComponent>(e, v);
        scene::set_local_position(w, e, centre);
        scene::set_local_scale(w, e, size);
    }

    // ADR-0017: a reflection capture box (capture point = centre).
    void reflection_probe(Vec3 centre, Vec3 size, f32 blend = 0.5f) {
        const Entity e = w.create("ReflectionProbe");
        gameplay::ReflectionProbeComponent p;
        p.blend_distance = blend;
        w.add<gameplay::ReflectionProbeComponent>(e, p);
        scene::set_local_position(w, e, centre);
        scene::set_local_scale(w, e, size);
    }

    void sun(f32 intensity = 3.0f) {
        light(LightKind::Directional, Vec3(1.0f, 0.96f, 0.9f), intensity, Vec3(0.0f), yaw_pitch(35.0f, -50.0f));
    }

    // 5 roughness steps x 2 rows (dielectric, metal) over a floor.
    void pbr_spheres() {
        const AssetId floor = material("floor", Vec3(0.5f), 0.0f, 0.8f);
        mesh("Floor", BuiltinMesh::Plane, floor, Vec3(0.0f, -1.0f, 0.0f), Vec3(1.5f, 1.0f, 1.0f));
        for (int row = 0; row < 2; ++row) {
            for (int i = 0; i < 5; ++i) {
                const f32   rough = 0.05f + 0.2375f * f32(i);
                const std::string name = std::format("sphere_{}_{}", row, i);
                const AssetId m = material(name.c_str(), row == 0 ? Vec3(0.8f, 0.1f, 0.1f) : Vec3(0.95f, 0.75f, 0.4f),
                                           row == 0 ? 0.0f : 1.0f, rough);
                mesh(name.c_str(), BuiltinMesh::Sphere, m, Vec3(-3.0f + 1.5f * f32(i), 1.4f - 1.5f * f32(row), 0.0f),
                     Vec3(1.2f));
            }
        }
        camera(Vec3(0.0f, 0.8f, 7.5f), 0.0f, -6.0f);
        sun();
    }
};

// The five particle presets side by side on a dim stage (content/scenes/particles.aescene).
void particle_stage(SceneBuilder& b) {
    const AssetId floor = b.material("stage_floor", Vec3(0.11f, 0.11f, 0.13f), 0.0f, 0.75f);
    const AssetId wall  = b.material("stage_wall", Vec3(0.05f, 0.055f, 0.075f), 0.0f, 0.9f);
    const AssetId stone = b.material("stage_stone", Vec3(0.18f, 0.17f, 0.16f), 0.0f, 0.8f);
    b.mesh("Floor", BuiltinMesh::Cube, floor, Vec3(0.0f, -0.25f, 0.0f), Vec3(40.0f, 0.5f, 16.0f));
    b.mesh("Wall", BuiltinMesh::Cube, wall, Vec3(0.0f, 5.0f, -2.6f), Vec3(40.0f, 10.0f, 0.3f));
    const char*          names[5]   = { "Fire", "Smoke", "Sparks", "Magic", "Rain" };
    const ParticlePreset presets[5] = { ParticlePreset::Fire, ParticlePreset::Smoke, ParticlePreset::Sparks,
                                        ParticlePreset::Magic, ParticlePreset::Rain };
    const f32            height[5]  = { 0.3f, 0.3f, 0.45f, 1.2f, 3.2f };
    for (int i = 0; i < 5; ++i) {
        const f32 x = -4.0f + 2.0f * f32(i);
        if (i < 3) {
            b.mesh("Pedestal", BuiltinMesh::Cube, stone, Vec3(x, 0.1f, 0.0f), Vec3(0.8f, 0.2f, 0.8f));
        }
        const Entity             e = b.w.create(names[i]);
        ParticleEmitterComponent c;
        apply_particle_preset(c, presets[i]);
        b.w.add<ParticleEmitterComponent>(e, c);
        scene::set_local_position(b.w, e, Vec3(x, height[i], 0.0f));
    }
    b.light(LightKind::Point, Vec3(1.0f, 0.45f, 0.12f), 4.0f, Vec3(-4.0f, 0.8f, 0.3f), Quat(1, 0, 0, 0), 4.0f);
    b.light(LightKind::Point, Vec3(0.45f, 0.4f, 1.0f), 2.5f, Vec3(2.0f, 1.2f, 0.3f), Quat(1, 0, 0, 0), 3.0f);
    b.light(LightKind::Directional, Vec3(0.75f, 0.8f, 1.0f), 1.2f, Vec3(0.0f, 5.0f, 0.0f), yaw_pitch(-35.0f, -40.0f));
    b.camera(Vec3(0.0f, 2.0f, 8.2f), 0.0f, -7.0f, 46.0f);
}

// ADR-0024: ground seen from head height - painted layers, rock on a steep bank, tiling far away.
void terrain_closeup(SceneBuilder& b) {
    auto             data = std::make_shared<TerrainData>(129);
    TerrainComponent t;
    t.data       = "golden.aeterrain";
    t.size       = 96.0f;
    t.resolution = 129;
    t.max_height = 32.0f;
    const TerrainShapeParams p = shape_params(t);
    generate_terrain_hills(*data, p, 5u, 3.0f, 24.0f);
    TerrainBrush brush;
    brush.mode     = TerrainBrushMode::Raise; // a steep bank on the right
    brush.radius   = 7.0f;
    brush.falloff  = 0.5f;
    brush.strength = 1.0f;
    for (int i = 0; i < 24; ++i) {
        apply_terrain_brush(*data, p, brush, 7.0f, 14.0f - 0.4f * f32(i), 0.05f);
    }
    brush.mode   = TerrainBrushMode::Paint;
    brush.radius = 4.0f;
    brush.layer  = 2; // a dirt path
    for (int i = 0; i < 40; ++i) {
        apply_terrain_brush(*data, p, brush, -1.0f + std::sin(0.35f * f32(i)) * 1.5f, 26.0f - f32(i), 0.2f);
    }
    brush.layer  = 3; // a sand patch
    brush.radius = 5.0f;
    apply_terrain_brush(*data, p, brush, -7.0f, 14.0f, 1.0f);
    data->mark_all_dirty();
    data->commit();
    terrain_library().put(t.data, data);
    const Entity e = b.w.create("Terrain");
    b.w.add<TerrainComponent>(e, t);
    const f32 eye = terrain_height_at(*data, p, 0.0f, 24.0f) + 2.2f;
    b.camera(Vec3(0.0f, eye, 24.0f), 0.0f, -13.0f, 55.0f);
    b.sun();
}

// ---- cases --------------------------------------------------------------------------------------

struct CaseContext {
    SceneBuilder              b;
    renderer::RendererSettings& settings;
    RenderBridgeSubsystem&    bridge;
};

struct GoldenCase {
    const char*                             name;
    const char*                             what;
    bool                                    needs_shadows = false;
    std::function<void(CaseContext&)>       build;
    f32                                     effects_step = 0.0f; // particle seconds per frame
    u32                                     channel_tolerance = golden::CompareOptions{}.channel_tolerance;
};

void flat_environment(CaseContext& c, Vec3 ambient = Vec3(0.02f)) {
    renderer::EnvironmentSettings env;
    env.ambient_color     = ambient;
    env.ambient_intensity = 1.0f;
    c.bridge.set_environment(env);
    c.settings.ibl = false;
}

// ADR-0024: a long stage for the post effects - posts receding into the distance, two near objects.
renderer::PostProcessSettings& post_stage(CaseContext& c) {
    SceneBuilder& b     = c.b;
    const AssetId floor = b.material("post_floor", Vec3(0.35f, 0.33f, 0.3f), 0.0f, 0.8f);
    const AssetId red   = b.material("post_red", Vec3(0.75f, 0.1f, 0.07f), 0.0f, 0.5f);
    const AssetId blue  = b.material("post_blue", Vec3(0.08f, 0.2f, 0.75f), 0.0f, 0.5f);
    const AssetId white = b.material("post_white", Vec3(0.85f), 0.0f, 0.6f);
    const AssetId glow  = b.material("post_glow", Vec3(0.05f), 0.0f, 0.5f, Vec3(6.0f, 4.0f, 1.0f));
    b.mesh("Floor", BuiltinMesh::Cube, floor, Vec3(0.0f, -0.25f, -28.0f), Vec3(30.0f, 0.5f, 72.0f));
    for (int i = 0; i < 9; ++i) {
        const f32 z = 1.0f - 4.0f * f32(i);
        b.mesh("Left", BuiltinMesh::Cube, i % 2 == 0 ? white : red, Vec3(-2.2f, 1.0f, z), Vec3(0.6f, 2.0f, 0.6f));
        b.mesh("Right", BuiltinMesh::Cube, i % 2 == 0 ? blue : white, Vec3(2.2f, 1.0f, z), Vec3(0.6f, 2.0f, 0.6f));
    }
    b.mesh("Near", BuiltinMesh::Sphere, red, Vec3(-0.9f, 1.0f, 3.4f), Vec3(0.6f));
    b.mesh("Focus", BuiltinMesh::Sphere, white, Vec3(0.5f, 0.7f, -1.0f), Vec3(1.4f));
    b.mesh("Lamp", BuiltinMesh::Sphere, glow, Vec3(0.3f, 2.2f, -11.0f), Vec3(0.5f));
    b.camera(Vec3(0.0f, 1.6f, 6.0f), 0.0f, -6.0f, 55.0f);
    b.sun();
    const Entity e = b.w.create("Post");
    b.w.add<gameplay::PostProcessComponent>(e);
    return b.w.try_get<gameplay::PostProcessComponent>(e)->settings;
}

// A 6 x 3 x 6 m room open towards the camera: white floor, ceiling and back wall, red left and
// green right wall, two white blocks, and a shadow-casting lamp under the ceiling (ADR-0016).
void room_with_lamp(CaseContext& c, bool mirror_floor = false) {
    flat_environment(c, Vec3(0.01f));
    const AssetId white = c.b.material("white", Vec3(0.8f), 0.0f, 0.9f);
    const AssetId red   = c.b.material("red", Vec3(0.8f, 0.08f, 0.06f), 0.0f, 0.9f);
    const AssetId green = c.b.material("green", Vec3(0.1f, 0.7f, 0.12f), 0.0f, 0.9f);
    const AssetId floor = mirror_floor ? c.b.material("polished", Vec3(0.9f), 1.0f, 0.08f) : white;
    c.b.mesh("Floor", BuiltinMesh::Cube, floor, Vec3(0.0f, -0.1f, 0.0f), Vec3(6.4f, 0.2f, 6.4f));
    if (mirror_floor) {
        const AssetId chrome = c.b.material("chrome", Vec3(0.95f), 1.0f, 0.12f);
        c.b.mesh("Ball", BuiltinMesh::Sphere, chrome, Vec3(0.0f, 0.5f, 1.4f));
    }
    c.b.mesh("Ceiling", BuiltinMesh::Cube, white, Vec3(0.0f, 3.1f, 0.0f), Vec3(6.4f, 0.2f, 6.4f));
    c.b.mesh("Back", BuiltinMesh::Cube, white, Vec3(0.0f, 1.5f, -3.1f), Vec3(6.4f, 3.4f, 0.2f));
    c.b.mesh("Left", BuiltinMesh::Cube, red, Vec3(-3.1f, 1.5f, 0.0f), Vec3(0.2f, 3.4f, 6.4f));
    c.b.mesh("Right", BuiltinMesh::Cube, green, Vec3(3.1f, 1.5f, 0.0f), Vec3(0.2f, 3.4f, 6.4f));
    c.b.mesh("Tall", BuiltinMesh::Cube, white, Vec3(-1.1f, 0.9f, -0.9f), Vec3(1.0f, 1.8f, 1.0f), yaw_pitch(20.0f, 0.0f));
    c.b.mesh("Short", BuiltinMesh::Cube, white, Vec3(1.2f, 0.45f, 0.6f), Vec3(1.0f, 0.9f, 1.0f), yaw_pitch(-15.0f, 0.0f));
    c.b.light(LightKind::Point, Vec3(1.0f, 0.95f, 0.85f), 25.0f, Vec3(0.0f, 2.6f, 0.0f), Quat(1, 0, 0, 0), 12.0f, true);
    c.b.camera(Vec3(0.0f, 1.5f, 7.6f), 0.0f, -3.0f, 55.0f);
}

// A lit room and a dark room side by side, open towards the camera, separated by a 10 cm wall
// that lies between two probe planes: the dark room shows any light leaking through it.
void two_rooms(CaseContext& c) {
    flat_environment(c, Vec3(0.005f));
    const AssetId white = c.b.material("white", Vec3(0.8f), 0.0f, 0.9f);
    c.b.mesh("Floor", BuiltinMesh::Cube, white, Vec3(0.0f, -0.1f, 0.0f), Vec3(6.0f, 0.2f, 4.4f));
    c.b.mesh("Ceiling", BuiltinMesh::Cube, white, Vec3(0.0f, 2.6f, 0.0f), Vec3(6.0f, 0.2f, 4.4f));
    c.b.mesh("Back", BuiltinMesh::Cube, white, Vec3(0.0f, 1.25f, -2.1f), Vec3(6.0f, 2.9f, 0.2f));
    c.b.mesh("Left", BuiltinMesh::Cube, white, Vec3(-2.9f, 1.25f, 0.0f), Vec3(0.2f, 2.9f, 4.4f));
    c.b.mesh("Right", BuiltinMesh::Cube, white, Vec3(2.9f, 1.25f, 0.0f), Vec3(0.2f, 2.9f, 4.4f));
    c.b.mesh("Divider", BuiltinMesh::Cube, white, Vec3(0.0f, 1.25f, 0.0f), Vec3(0.1f, 2.5f, 4.2f));
    c.b.mesh("Crate", BuiltinMesh::Cube, white, Vec3(1.2f, 0.4f, -0.8f), Vec3(0.8f), yaw_pitch(25.0f, 0.0f));
    c.b.light(LightKind::Point, Vec3(1.0f, 0.95f, 0.85f), 6.0f, Vec3(-1.4f, 2.0f, 0.0f), Quat(1, 0, 0, 0), 12.0f,
              true);
    c.b.camera(Vec3(0.0f, 1.3f, 6.6f), 0.0f, 0.0f, 50.0f);
}

const std::vector<GoldenCase>& cases() {
    static const std::vector<GoldenCase> list = {
        { "pbr_spheres", "metal/roughness sweep, sun + procedural sky IBL, full post chain", false,
          [](CaseContext& c) { c.b.pbr_spheres(); } },
        { "pbr_spheres_no_post", "the PBR sweep without SSAO, bloom and TAA", false,
          [](CaseContext& c) {
              c.b.pbr_spheres();
              c.settings.ssao  = false;
              c.settings.bloom = false;
              c.settings.taa   = false;
          } },
        { "punctual_lights", "coloured point lights and a spot light, flat ambient, no IBL", false,
          [](CaseContext& c) {
              flat_environment(c);
              const AssetId floor = c.b.material("floor", Vec3(0.7f), 0.0f, 0.6f);
              const AssetId white = c.b.material("white", Vec3(0.9f), 0.0f, 0.4f);
              c.b.mesh("Floor", BuiltinMesh::Plane, floor, Vec3(0.0f));
              c.b.mesh("CubeA", BuiltinMesh::Cube, white, Vec3(-1.5f, 0.5f, 0.0f), Vec3(1.0f), yaw_pitch(30.0f, 0.0f));
              c.b.mesh("CubeB", BuiltinMesh::Cube, white, Vec3(1.5f, 0.5f, -0.5f), Vec3(1.0f), yaw_pitch(-20.0f, 0.0f));
              c.b.mesh("Ball", BuiltinMesh::Sphere, white, Vec3(0.0f, 0.5f, 1.2f));
              c.b.light(LightKind::Point, Vec3(1.0f, 0.2f, 0.1f), 15.0f, Vec3(-2.5f, 1.5f, 1.5f), Quat(1, 0, 0, 0), 8.0f);
              c.b.light(LightKind::Point, Vec3(0.1f, 0.4f, 1.0f), 15.0f, Vec3(2.5f, 1.5f, 1.5f), Quat(1, 0, 0, 0), 8.0f);
              c.b.light(LightKind::Spot, Vec3(1.0f, 1.0f, 0.8f), 40.0f, Vec3(0.0f, 4.0f, 1.0f), yaw_pitch(0.0f, -80.0f), 10.0f);
              c.b.camera(Vec3(0.0f, 3.0f, 6.5f), 0.0f, -22.0f);
          } },
        { "emissive_bloom", "emissive spheres in a dark scene with strong bloom", false,
          [](CaseContext& c) {
              flat_environment(c, Vec3(0.005f));
              c.settings.bloom_intensity = 0.15f;
              const AssetId floor = c.b.material("floor", Vec3(0.2f), 0.0f, 0.9f);
              c.b.mesh("Floor", BuiltinMesh::Plane, floor, Vec3(0.0f, -0.5f, 0.0f));
              const Vec3 colors[3] = { Vec3(4.0f, 0.6f, 0.2f), Vec3(0.3f, 3.0f, 0.6f), Vec3(0.4f, 0.8f, 5.0f) };
              for (int i = 0; i < 3; ++i) {
                  const std::string name = std::format("glow_{}", i);
                  const AssetId     m    = c.b.material(name.c_str(), Vec3(0.05f), 0.0f, 0.5f, colors[i]);
                  c.b.mesh(name.c_str(), BuiltinMesh::Sphere, m, Vec3(-2.0f + 2.0f * f32(i), 0.3f, 0.0f));
              }
              c.b.camera(Vec3(0.0f, 1.5f, 5.5f), 0.0f, -14.0f);
          } },
        { "translucency", "alpha-blended materials over opaque geometry", false,
          [](CaseContext& c) {
              const AssetId floor = c.b.material("floor", Vec3(0.6f), 0.0f, 0.7f);
              const AssetId blue  = c.b.material("blue", Vec3(0.1f, 0.2f, 0.9f), 0.0f, 0.4f);
              const AssetId glass = c.b.material("glass", Vec3(1.0f, 0.3f, 0.2f), 0.0f, 0.1f, Vec3(0.0f), 0.4f);
              c.b.mesh("Floor", BuiltinMesh::Plane, floor, Vec3(0.0f));
              c.b.mesh("Back", BuiltinMesh::Cube, blue, Vec3(0.0f, 0.75f, -1.0f), Vec3(1.5f));
              c.b.mesh("Glass", BuiltinMesh::Cube, glass, Vec3(0.4f, 0.6f, 0.6f), Vec3(1.2f), yaw_pitch(25.0f, 0.0f));
              c.b.camera(Vec3(0.0f, 2.2f, 5.0f), 0.0f, -18.0f);
              c.b.sun();
          } },
        { "debug_normals", "DebugView::Normals on the PBR sweep", false,
          [](CaseContext& c) {
              c.b.pbr_spheres();
              c.settings.debug_view = renderer::DebugView::Normals;
          } },
        { "debug_albedo", "DebugView::Albedo on the PBR sweep", false,
          [](CaseContext& c) {
              c.b.pbr_spheres();
              c.settings.debug_view = renderer::DebugView::Albedo;
          } },
        { "debug_roughness", "DebugView::Roughness on the PBR sweep", false,
          [](CaseContext& c) {
              c.b.pbr_spheres();
              c.settings.debug_view = renderer::DebugView::Roughness;
          } },
        { "spot_shadows", "two shadow-casting spot lights over cubes and a sphere (ADR-0012)", false,
          [](CaseContext& c) {
              flat_environment(c, Vec3(0.01f));
              const AssetId floor = c.b.material("floor", Vec3(0.75f), 0.0f, 0.8f);
              const AssetId grey  = c.b.material("grey", Vec3(0.6f), 0.0f, 0.5f);
              c.b.mesh("Floor", BuiltinMesh::Plane, floor, Vec3(0.0f));
              c.b.mesh("Pillar", BuiltinMesh::Cube, grey, Vec3(-1.2f, 1.0f, 0.0f), Vec3(0.6f, 2.0f, 0.6f));
              c.b.mesh("Box", BuiltinMesh::Cube, grey, Vec3(1.3f, 0.4f, 0.6f), Vec3(0.8f), yaw_pitch(35.0f, 0.0f));
              c.b.mesh("Ball", BuiltinMesh::Sphere, grey, Vec3(0.2f, 0.5f, -1.4f));
              c.b.light(LightKind::Spot, Vec3(1.0f, 0.95f, 0.85f), 60.0f, Vec3(-3.0f, 4.5f, 2.5f),
                        glm::quatLookAt(glm::normalize(Vec3(0.55f, -0.75f, -0.4f)), Vec3(0, 1, 0)), 14.0f, true);
              c.b.light(LightKind::Spot, Vec3(0.4f, 0.6f, 1.0f), 40.0f, Vec3(3.5f, 3.5f, -1.0f),
                        glm::quatLookAt(glm::normalize(Vec3(-0.7f, -0.7f, 0.1f)), Vec3(0, 1, 0)), 12.0f, true);
              c.b.camera(Vec3(0.0f, 5.5f, 8.0f), 0.0f, -32.0f);
          } },
        { "point_shadows", "a shadow-casting point light among pillars and a back wall (ADR-0015)", false,
          [](CaseContext& c) {
              flat_environment(c, Vec3(0.01f));
              const AssetId floor = c.b.material("floor", Vec3(0.75f), 0.0f, 0.8f);
              const AssetId grey  = c.b.material("grey", Vec3(0.6f), 0.0f, 0.5f);
              c.b.mesh("Floor", BuiltinMesh::Plane, floor, Vec3(0.0f));
              c.b.mesh("Wall", BuiltinMesh::Cube, floor, Vec3(0.0f, 1.5f, -3.2f), Vec3(9.0f, 3.0f, 0.2f));
              // Pillars all around the lamp: shadows fall across every horizontal cube face and
              // the face seams (diagonals), onto the floor and the wall.
              for (int i = 0; i < 6; ++i) {
                  const f32 a = glm::radians(30.0f + 60.0f * f32(i));
                  c.b.mesh("Pillar", BuiltinMesh::Cube, grey, Vec3(std::cos(a) * 1.6f, 0.6f, std::sin(a) * 1.6f - 0.4f),
                           Vec3(0.3f, 1.2f, 0.3f));
              }
              c.b.mesh("Ball", BuiltinMesh::Sphere, grey, Vec3(0.0f, 0.35f, -0.4f), Vec3(0.7f));
              c.b.light(LightKind::Point, Vec3(1.0f, 0.9f, 0.75f), 30.0f, Vec3(0.0f, 1.5f, -0.4f), Quat(1, 0, 0, 0), 12.0f,
                        true);
              c.b.camera(Vec3(0.0f, 5.0f, 6.5f), 0.0f, -38.0f);
          } },
        { "gi_room", "dynamic GI: a lamp in a red / green / white room, colour bleeding (ADR-0016)", false,
          [](CaseContext& c) {
              room_with_lamp(c);
              c.b.gi_volume(Vec3(0.0f, 1.5f, 0.0f), Vec3(5.8f, 2.8f, 5.8f), 1.0f);
              // Converge within the warm-up: every probe is re-captured each frame (4 x 7 x 7 = 196
              // probes, 64 per frame), so the 40 frames give ~13 bounces.
              c.settings.gi_probes_per_frame = 64;
          } },
        { "gi_room_off", "the gi_room scene without GI (flat ambient only), for comparison", false,
          [](CaseContext& c) { room_with_lamp(c); } },
        { "gi_wall", "GI visibility: a lit and a dark room behind a thin wall, no light leak (ADR-0016)", false,
          [](CaseContext& c) {
              two_rooms(c);
              c.b.gi_volume(Vec3(0.0f, 1.25f, 0.0f), Vec3(5.0f, 2.2f, 3.6f), 1.0f);
              c.settings.gi_probes_per_frame = 64;
          } },
        { "gi_volumes", "two overlapping GI volumes (a coarse one and a dense one) sharing one budget", false,
          [](CaseContext& c) {
              room_with_lamp(c);
              c.b.gi_volume(Vec3(0.0f, 1.5f, 0.0f), Vec3(5.8f, 2.8f, 5.8f), 1.5f);
              c.b.gi_volume(Vec3(-1.5f, 1.2f, 0.0f), Vec3(2.6f, 2.2f, 4.0f), 0.8f);
              c.settings.gi_probes_per_frame = 64;
          } },
        { "reflections", "reflection probe: a polished floor and a chrome ball mirror the room (ADR-0017)", false,
          [](CaseContext& c) {
              room_with_lamp(c, true);
              // The box encloses the room (walls included) so the floor lies well inside it.
              c.b.reflection_probe(Vec3(0.0f, 1.5f, 0.0f), Vec3(6.6f, 3.6f, 6.6f), 0.2f);
          } },
        { "ssr", "screen-space reflections on the reflections room: the floor mirrors the boxes themselves", false,
          [](CaseContext& c) {
              room_with_lamp(c, true);
              c.b.reflection_probe(Vec3(0.0f, 1.5f, 0.0f), Vec3(6.6f, 3.6f, 6.6f), 0.2f);
              c.settings.ssr = true;
          } },
        { "reflections_off", "the reflections room without a probe (flat ambient reflection only)", false,
          [](CaseContext& c) { room_with_lamp(c, true); } },
        { "particles", "GPU particles: fire, smoke, sparks, magic and rain", false,
          [](CaseContext& c) {
              flat_environment(c, Vec3(0.06f, 0.07f, 0.09f));
              particle_stage(c.b);
          },
          1.0f / 12.0f },
        { "lod", "levels of detail by distance, shown by the LOD debug view", false,
          [](CaseContext& c) {
              flat_environment(c);
              const AssetId  white = c.b.material("white", Vec3(0.8f), 0.0f, 0.6f);
              const AssetId  dense = assets::make_asset_id("golden", "dense_sphere");
              assets::MeshData ball = make_sphere_mesh(0.5f, 128, 64);
              assets::generate_lods(ball);
              c.b.cache.add_mesh(dense, ball, "dense_sphere");
              const f32 distance[6] = { 2.0f, 2.8f, 4.0f, 6.0f, 10.0f, 18.0f };
              for (int i = 0; i < 6; ++i) {
                  const Entity e = c.b.w.create("Ball");
                  MeshRendererComponent mr;
                  mr.mesh     = dense;
                  mr.material = white;
                  c.b.w.add<MeshRendererComponent>(e, mr);
                  // Spread across the view (two rows), receding: the same mesh ever smaller on screen.
                  scene::set_local_position(c.b.w, e, Vec3(0.2f * (f32(i % 3) - 1.0f) * 1.6f * distance[i],
                                                           (i < 3 ? -0.13f : 0.13f) * distance[i], 4.0f - distance[i]));
                  scene::set_local_scale(c.b.w, e, Vec3(0.6f));
              }
              c.settings.debug_view = renderer::DebugView::Lod;
              c.settings.lod_pixel_error = 0.1f; // a small image: several levels in one view
              c.b.camera(Vec3(0.0f, 0.0f, 4.0f), 0.0f, 0.0f);
          } },
        { "terrain", "terrain layers blended per pixel, seen from head height (ADR-0024)", false,
          [](CaseContext& c) { terrain_closeup(c.b); }, 0.0f,
          10 }, // fine grain everywhere: Mesa 26.2 filters it up to 10 / 255 away from 25.2
        { "post_exposure", "auto exposure brightens a dimly lit stage (ADR-0024)", false,
          [](CaseContext& c) {
              post_stage(c).auto_exposure = true;
              flat_environment(c, Vec3(0.01f));
              c.b.w.registry().view<LightComponent>().each([](LightComponent& l) { l.intensity = 0.25f; });
          } },
        { "post_fog", "exponential height fog with sun in-scattering over geometry and sky (ADR-0024)", false,
          [](CaseContext& c) {
              renderer::PostProcessSettings& p = post_stage(c);
              p.fog                = true;
              p.fog_density        = 0.06f;
              p.fog_height_falloff = 0.35f;
          } },
        { "post_grading", "colour grading and vignette (ADR-0024)", false,
          [](CaseContext& c) {
              renderer::PostProcessSettings& p = post_stage(c);
              p.color_grading         = true;
              p.exposure_compensation = 0.3f;
              p.contrast              = 1.25f;
              p.saturation            = 1.3f;
              p.temperature           = 0.45f;
              p.lift                  = Vec3(0.0f, 0.01f, 0.04f);
              p.gamma                 = Vec3(1.05f, 1.0f, 0.95f);
              p.vignette              = 0.55f;
          } },
        { "post_dof", "depth of field focused on the middle sphere (ADR-0024)", false,
          [](CaseContext& c) {
              renderer::PostProcessSettings& p = post_stage(c);
              p.depth_of_field = true;
              p.focus_distance = 7.0f;
              p.aperture       = 3.0f;
              p.max_blur       = 3.0f;
          } },
        { "shadows", "cascaded sun shadows from a column of cubes", true,
          [](CaseContext& c) {
              const AssetId floor = c.b.material("floor", Vec3(0.8f), 0.0f, 0.7f);
              const AssetId grey  = c.b.material("grey", Vec3(0.5f), 0.0f, 0.5f);
              c.b.mesh("Floor", BuiltinMesh::Plane, floor, Vec3(0.0f), Vec3(2.0f, 1.0f, 2.0f));
              for (int i = 0; i < 4; ++i) {
                  c.b.mesh("Cube", BuiltinMesh::Cube, grey, Vec3(-3.0f + 2.0f * f32(i), 0.5f + 0.5f * f32(i), 0.0f),
                           Vec3(1.0f, 1.0f + f32(i), 1.0f));
              }
              c.b.camera(Vec3(0.0f, 5.0f, 9.0f), 0.0f, -28.0f);
              c.b.sun(4.0f);
          } },
    };
    return list;
}

const GoldenCase* find_case(std::string_view name) {
    for (const GoldenCase& c : cases()) {
        if (name == c.name) return &c;
    }
    return nullptr;
}

// ---- the harness app ----------------------------------------------------------------------------

struct GoldenArgs {
    std::string case_name;
    bool        update = false;
    bool        list   = false;
    bool        no_mesh_shading = false;
    fs::path    reference_dir;
    fs::path    output_dir;
    bool        usage_error = false;
};

class GoldenApp final : public Application {
public:
    GoldenApp(AppDesc desc, GoldenArgs args, const GoldenCase& c)
        : Application(std::move(desc)), args_(std::move(args)), case_(c) {}

    [[nodiscard]] int result() const noexcept { return result_; }

protected:
    Result<void> on_init() override {
        const std::string adapter = device().features().adapter_name;
        device_class_ = golden::device_class(adapter);
        if (case_.needs_shadows && !renderer().settings().shadows) {
            AE_LOG_WARN("Golden", "{}: skipped - shadows are unavailable on '{}'", case_.name, adapter);
            result_ = kExitSkip;
            request_exit(0);
            return {};
        }
        rhi::TextureDesc td;
        td.type       = rhi::TextureType::Tex2D;
        td.format     = rhi::Format::RGBA8Unorm;
        td.width      = kWidth;
        td.height     = kHeight;
        td.usage      = rhi::TextureUsage::ColorAttach | rhi::TextureUsage::TransferSrc | rhi::TextureUsage::Sampled;
        td.debug_name = "GoldenTarget";
        target_       = device().create_texture(td);
        if (!target_.is_valid()) {
            return Error{ ErrorCode::OutOfMemory, "cannot create the golden render target" };
        }
        set_render_extent(UVec2(kWidth, kHeight));
        if (args_.no_mesh_shading) {
            renderer().settings().mesh_shading = false;
        }

        auto* bridge = find_subsystem<RenderBridgeSubsystem>();
        if (bridge == nullptr || bridge->cache() == nullptr) {
            return Error{ ErrorCode::NotInitialized, "render bridge missing" };
        }
        CaseContext ctx{ SceneBuilder{ world(), *bridge->cache() }, renderer().settings(), *bridge };
        case_.build(ctx);
        AE_LOG_INFO("Golden", "case '{}' ({}) on '{}' [{}]", case_.name, case_.what, adapter, device_class_);
        return {};
    }

    void on_update(const FrameTime&) override {
        if (result_ != -1 || rendered_ < kWarmupFrames) {
            return;
        }
        // The last warm-up frame was submitted by the previous end_frame; read it back.
        device().wait_idle();
        auto rb = rhi::read_texture_rgba8(device(), target_, rhi::ResourceState::TransferSrc);
        if (!rb) {
            AE_LOG_ERROR("Golden", "readback failed: {}", rb.error().message);
            finish(1);
            return;
        }
        golden::Image actual{ rb->width, rb->height, std::move(rb->rgba8) };
        finish(evaluate(actual));
    }

    void on_render_frame(rhi::FrameInfo& frame, renderer::RenderScene& scene) override {
        rhi::CommandList& cmd = *frame.cmd;
        if (target_.is_valid()) {
            renderer().resize(UVec2(kWidth, kHeight));
            scene.view.viewport = UVec2(kWidth, kHeight);
            renderer::RenderTarget t;
            t.texture       = target_;
            t.format        = rhi::Format::RGBA8Unorm;
            t.extent        = UVec2(kWidth, kHeight);
            t.initial_state = rendered_ == 0 ? rhi::ResourceState::Undefined : rhi::ResourceState::TransferSrc;
            t.final_state   = rhi::ResourceState::TransferSrc;
            scene.particle_time = static_cast<f64>(case_.effects_step) * static_cast<f64>(rendered_);
            scene.post.delta_time = 1.0f / 60.0f; // exposure adaptation independent of the machine
            renderer().render(scene, cmd, t);
            ++rendered_;
        }
        // The swapchain image only needs to be presentable.
        cmd.barrier(frame.swapchain_image, rhi::ResourceState::Undefined, rhi::ResourceState::ColorAttachment);
        rhi::RenderingInfo clear;
        clear.render_area = frame.extent;
        clear.color       = { rhi::ColorAttachment{ frame.swapchain_image, 0, 0, rhi::LoadOp::Clear, rhi::StoreOp::Store,
                                                    Vec4(0.0f, 0.0f, 0.0f, 1.0f) } };
        cmd.begin_rendering(clear);
        cmd.end_rendering();
    }

    void on_shutdown() override {
        if (target_.is_valid()) {
            device().wait_idle();
            device().destroy(target_);
        }
        if (result_ == -1) {
            AE_LOG_ERROR("Golden", "{}: exited before the capture frame", case_.name);
            result_ = 1;
        }
    }

private:
    void finish(int code) {
        result_ = code;
        request_exit(0);
    }

    int evaluate(const golden::Image& actual) {
        const fs::path ref_file = args_.reference_dir / device_class_ / (std::string(case_.name) + ".png");
        if (args_.update) {
            if (auto s = golden::save_png(ref_file, actual); !s) {
                AE_LOG_ERROR("Golden", "{}", s.error().message);
                return 1;
            }
            AE_LOG_INFO("Golden", "{}: reference written to {}", case_.name, ref_file.generic_string());
            return 0;
        }
        auto reference = golden::load_png(ref_file);
        if (!reference) {
            AE_LOG_WARN("Golden", "{}: skipped - no reference for device class '{}' ({}); record one with --update",
                        case_.name, device_class_, ref_file.generic_string());
            save_outputs(actual, nullptr);
            return kExitSkip;
        }
        golden::CompareOptions options;
        options.channel_tolerance = case_.channel_tolerance;
        const golden::CompareResult r = golden::compare_images(actual, *reference, options);
        if (r.passed) {
            AE_LOG_INFO("Golden", "{}: {}", case_.name, r.summary);
            return 0;
        }
        AE_LOG_ERROR("Golden", "{}: {}", case_.name, r.summary);
        save_outputs(actual, &*reference);
        return 1;
    }

    void save_outputs(const golden::Image& actual, const golden::Image* reference) {
        const fs::path base = args_.output_dir / device_class_;
        const fs::path act  = base / (std::string(case_.name) + ".actual.png");
        if (golden::save_png(act, actual)) {
            AE_LOG_INFO("Golden", "actual image: {}", act.generic_string());
        }
        if (reference != nullptr) {
            const golden::Image diff = golden::make_diff_image(actual, *reference);
            const fs::path      dif  = base / (std::string(case_.name) + ".diff.png");
            if (diff.valid() && golden::save_png(dif, diff)) {
                AE_LOG_INFO("Golden", "diff image: {}", dif.generic_string());
            }
        }
    }

    GoldenArgs         args_;
    const GoldenCase&  case_;
    std::string        device_class_;
    rhi::TextureHandle target_;
    u64                rendered_ = 0;
    int                result_   = -1;
};

GoldenArgs parse_args(int argc, char** argv) {
    GoldenArgs a;
    for (int i = 1; i < argc; ++i) {
        const char* s = argv[i];
        auto        value = [&](fs::path& out) {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "aether-golden: %s needs a value\n", s);
                a.usage_error = true;
                return;
            }
            out = argv[++i];
        };
        if (std::strcmp(s, "--case") == 0) {
            fs::path p;
            value(p);
            a.case_name = p.string();
        } else if (std::strcmp(s, "--update") == 0) {
            a.update = true;
        } else if (std::strcmp(s, "--list") == 0) {
            a.list = true;
        } else if (std::strcmp(s, "--no-mesh-shading") == 0) {
            a.no_mesh_shading = true;
        } else if (std::strcmp(s, "--reference-dir") == 0) {
            value(a.reference_dir);
        } else if (std::strcmp(s, "--output-dir") == 0) {
            value(a.output_dir);
        }
    }
    if (a.reference_dir.empty()) a.reference_dir = paths::engine_root() / "tests/golden/reference";
    if (a.output_dir.empty()) a.output_dir = paths::executable_dir() / "golden_out";
    return a;
}

} // namespace

int main(int argc, char** argv) {
    GoldenArgs args = parse_args(argc, argv);
    if (args.usage_error) {
        return 2;
    }
    if (args.list) {
        for (const GoldenCase& c : cases()) {
            std::printf("%-22s %s%s\n", c.name, c.what, c.needs_shadows ? " [needs shadows]" : "");
        }
        return 0;
    }
    const GoldenCase* c = find_case(args.case_name);
    if (c == nullptr) {
        std::fprintf(stderr, "aether-golden: unknown or missing --case '%s' (see --list)\n", args.case_name.c_str());
        return 2;
    }

    AppDesc defaults;
    defaults.window.title     = std::string("Aether golden - ") + c->name;
    defaults.window.width     = kWidth;
    defaults.window.height    = kHeight;
    defaults.window.resizable = false;
    defaults.imgui            = false;
    defaults.vsync            = false;
    defaults.max_frames       = kWarmupFrames + 10; // safety net
    const AppDesc desc = parse_command_line(argc, argv, defaults);

    GoldenApp app(desc, std::move(args), *c);
    if (auto init = app.initialize(); !init) {
        AE_LOG_ERROR("Golden", "initialization failed: {}", init.error().message);
        return 1;
    }
    app.run();
    return app.result();
}
