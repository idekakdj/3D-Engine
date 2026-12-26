// aether/renderer/render_scene.h — the immutable-per-frame render input DTO.
//
// FROZEN CONTRACT (ADR-0001 / blueprint §7.5). The renderer consumes a RenderScene
// snapshot each frame and NEVER reaches into the ECS. Gameplay/editor PRODUCE it;
// physics appends debug lines; animation writes skinning palettes. Handles here are
// RENDERER-OWNED (register_* on the Renderer), decoupling the renderer from assets.
#pragma once

#include "aether/core/handle.h"
#include "aether/core/math.h"
#include "aether/core/types.h"

#include <vector>

namespace aether::renderer {

// Renderer-owned resource handles (phantom-tagged; see Renderer::register_*).
struct MeshTag; struct MaterialTag; struct TextureTag; struct EnvTag;
using MeshHandle     = Handle<MeshTag>;
using MaterialHandle = Handle<MaterialTag>;
using TextureHandle  = Handle<TextureTag>;
using EnvHandle      = Handle<EnvTag>;

// Camera / view parameters for the frame.
struct RenderView {
    Mat4  view{ 1.0f };
    Mat4  proj{ 1.0f };
    Mat4  view_proj{ 1.0f };
    Vec3  camera_position{ 0.0f };
    f32   near_z = 0.1f;
    f32   far_z  = 1000.0f;
    UVec2 viewport{ 1280, 720 };
    f32   exposure = 1.0f;
};

enum class LightType : u8 { Directional = 0, Point, Spot };

struct RenderLight {
    LightType type = LightType::Point;
    Vec3      position{ 0.0f };
    Vec3      direction{ 0.0f, -1.0f, 0.0f };
    Vec3      color{ 1.0f };
    f32       intensity = 1.0f;
    f32       range = 10.0f;          // point/spot
    f32       inner_cone = 0.9f;      // spot cos(angle)
    f32       outer_cone = 0.8f;      // spot cos(angle)
    bool      cast_shadows = false;
};

// One drawable instance. `first_joint`/`joint_count` index into `joint_matrices`
// when the mesh is skinned (animation fills the palette; renderer uploads it).
struct RenderMeshInstance {
    MeshHandle     mesh;
    MaterialHandle material;
    u32            submesh = 0;
    Mat4           transform{ 1.0f };
    AABB           world_bounds{};
    u32            flags = 0;         // bit 0 = casts shadow, bit 1 = skinned, ...
    u32            first_joint = kInvalidU32;
    u32            joint_count = 0;
    // ADR-0009 (additive): caller-defined id written to the picking buffer; 0 = not pickable.
    // The gameplay bridge stores (entity index + 1).
    u32            user_id = 0;
};

// Debug line (1px on Intel Arc — no wideLines; see ADR-0001). Physics/anim emit these.
struct RenderLine {
    Vec3 a{ 0.0f };
    Vec3 b{ 0.0f };
    u32  color_a = 0xFFFFFFFFu; // packed RGBA8
    u32  color_b = 0xFFFFFFFFu;
};

// Environment / image-based lighting for the frame.
struct EnvironmentSettings {
    EnvHandle skybox;                 // prefiltered environment (invalid => flat ambient)
    Vec3      ambient_color{ 0.03f };
    f32       ambient_intensity = 1.0f;
    f32       skybox_lod = 0.0f;
};

// ADR-0016 (additive): dynamic diffuse global illumination from an irradiance probe grid over an
// axis-aligned box. The renderer re-captures a few probes every frame (direct light + shadows +
// the previous GI = multiple bounces) and shades indirect diffuse light from them inside the box
// (IBL / flat ambient outside, blended over one probe cell at the border).
struct GiVolume {
    bool enabled = false;
    Vec3 min{ 0.0f };
    Vec3 max{ 0.0f };
    UVec3 probe_counts{ 0 }; // per axis, each clamped to [2, 64]; <= 32768 probes in total
    f32  intensity = 1.0f;
};

// ADR-0017 (additive): a reflection capture probe. The renderer captures a cubemap of the scene at
// `position` (re-captured when the probe changes, and continuously when reflection_realtime is on)
// and uses it, projected onto the box, for the specular reflections of surfaces inside the box
// (the sky outside; the smallest containing box wins, blended over `blend_distance`).
struct ReflectionProbe {
    u32  id = 0;                // stable identity across frames (e.g. entity index + 1); 0 = invalid
    Vec3 position{ 0.0f };      // capture point
    Vec3 box_min{ 0.0f };       // influence + projection box (world, axis-aligned)
    Vec3 box_max{ 0.0f };
    f32  intensity = 1.0f;
    f32  blend_distance = 1.0f; // metres over which the probe fades in from the box faces
};

// Particles (additive). The renderer keeps the particle state of an emitter on the GPU, keyed by
// `id`, and drops it when the id is missing from a frame. The descriptor is state, not events, so
// rendering the same scene twice changes nothing: particles move by the difference of
// RenderScene::particle_time between renders (at most 0.1 s; 0 = paused), and `burst_total` /
// `restart` are counters whose increase the renderer acts on.
enum class ParticleShape : u8 { Cone = 0, Sphere, Box };
enum class ParticleBlend : u8 { Additive = 0, Alpha };
enum class ParticleSprite : u8 { SoftDot = 0, Smoke, Flame, Star };

struct RenderParticleEmitter {
    u32            id = 0;              // stable identity across frames; 0 = ignored
    Mat4           transform{ 1.0f };   // emitter to world (shape offsets are scaled by it)
    u32            max_particles = 1000;
    u32            seed = 1;
    bool           playing = true;      // false: nothing new is emitted, live particles finish
    bool           loop = true;
    f32            duration = 0.0f;     // seconds of one emission cycle; 0 = endless
    f32            rate = 10.0f;        // particles per second
    u32            burst = 0;           // particles emitted at the start of every cycle
    u32            burst_total = 0;     // particles requested so far (bursts from gameplay)
    u32            restart = 0;         // a new value starts the emission cycle again
    Vec2           lifetime{ 1.0f };    // min, max seconds
    Vec2           speed{ 1.0f };       // min, max m/s
    ParticleShape  shape = ParticleShape::Cone;
    f32            radius = 0.1f;       // Cone base disc / Sphere
    f32            cone_angle = 0.3f;   // radians around `direction` (Cone, Box)
    Vec3           box_half{ 0.5f };    // Box
    Vec3           direction{ 0.0f, 1.0f, 0.0f }; // emitter space
    Vec3           gravity{ 0.0f };     // world acceleration, m/s^2
    f32            drag = 0.0f;         // 1/s
    f32            turbulence = 0.0f;   // m/s^2
    Vec3           size{ 0.1f };        // diameter at start, middle, end of life (m)
    Vec4           color_start{ 1.0f }; // linear RGB (may exceed 1) + opacity
    Vec4           color_mid{ 1.0f };
    Vec4           color_end{ 1.0f, 1.0f, 1.0f, 0.0f };
    ParticleBlend  blend = ParticleBlend::Additive;
    ParticleSprite sprite = ParticleSprite::SoftDot; // ignored with a texture
    TextureHandle  texture;             // optional; RGBA multiplied with the colour
    f32            stretch = 0.0f;      // > 0: streak along the velocity, stretch * speed longer
    f32            softness = 0.3f;     // soft fade distance against scene depth (m)
    bool           local_space = false; // particles move with the emitter
    bool           lit = false;         // sun + ambient / GI lighting (smoke)
    bool           collision = false;   // against the scene depth buffer (visible surfaces only)
    f32            bounce = 0.4f;       // restitution; 0 = particles die on impact
};

// The frame's complete render input. Rebuilt (or double-buffered) each frame.
struct RenderScene {
    RenderView                      view{};
    EnvironmentSettings             environment{};
    GiVolume                        gi{};           // ADR-0016
    std::vector<ReflectionProbe>    reflection_probes; // ADR-0017 (<= 8 are used)
    std::vector<RenderMeshInstance> instances;
    std::vector<RenderLight>        lights;
    std::vector<RenderLine>         debug_lines;
    std::vector<Mat4>               joint_matrices; // global skinning palette pool
    std::vector<RenderParticleEmitter> particle_emitters;
    f64                             particle_time = 0.0; // simulation clock of the particles (s)

    void clear() {
        instances.clear();
        lights.clear();
        debug_lines.clear();
        joint_matrices.clear();
        reflection_probes.clear();
        particle_emitters.clear(); // particle_time is kept
    }
};

} // namespace aether::renderer
