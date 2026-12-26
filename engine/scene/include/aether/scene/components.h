// aether/scene/components.h — the core ECS components.
// FROZEN CONTRACT (ADR-0001). Scene stores stable AssetIds, never renderer/asset
// handles (removes scene->assets/renderer sideways deps). Reflection annotations are
// no-ops today (blueprint §5.4) but the syntax is final.
#pragma once

#include "aether/core/handle.h"
#include "aether/core/math.h"
#include "aether/core/reflect.h"
#include "aether/core/types.h"
#include "aether/scene/entity.h"

#include <string>

namespace aether {

struct NameComponent {
    std::string name = "Entity";
    AE_REFLECT(NameComponent, AE_FIELD(name))
};

struct TagComponent {
    u32 tag = 0;
};

// Local TRS + cached world matrix (recomputed by World::update_transforms()).
struct TransformComponent {
    Transform local{};
    Mat4      world{ 1.0f };
    bool      dirty = true;

    AE_REFLECT(TransformComponent, AE_FIELD(local))
};

// Intrusive hierarchy links (parent/child/sibling). kNullEntity terminates.
struct HierarchyComponent {
    Entity parent = kNullEntity;
    Entity first_child = kNullEntity;
    Entity next_sibling = kNullEntity;
    Entity prev_sibling = kNullEntity;
    u32    child_count = 0;
};

struct VisibilityComponent {
    bool visible = true;
    bool visible_in_hierarchy = true; // computed
};

// Drawable. Resolved to renderer handles by the asset->render bridge in gameplay.
struct MeshRendererComponent {
    AssetId mesh;
    AssetId material;
    bool    cast_shadows = true;
    AABB    local_bounds{};

    AE_REFLECT(MeshRendererComponent,
        AE_FIELD(mesh), AE_FIELD(material), AE_FIELD(cast_shadows))
};

enum class LightKind : u8 { Directional = 0, Point, Spot };

struct LightComponent {
    LightKind kind = LightKind::Point;
    Vec3      color{ 1.0f };
    f32       intensity = 1.0f;
    f32       range = 10.0f;
    f32       inner_cone_deg = 30.0f;
    f32       outer_cone_deg = 35.0f;
    bool      cast_shadows = false;

    AE_REFLECT(LightComponent,
        AE_FIELD(color), AE_FIELD(intensity), AE_FIELD(range), AE_FIELD(cast_shadows))
};

struct CameraComponent {
    f32  fov_y_deg = 60.0f;
    f32  near_z = 0.1f;
    f32  far_z  = 1000.0f;
    bool primary = true;

    AE_REFLECT(CameraComponent,
        AE_FIELD(fov_y_deg), AE_FIELD(near_z), AE_FIELD(far_z), AE_FIELD(primary))
};

// Particle effects (additive). Presets fill the fields (scene/particle_presets.h).
enum class ParticlePreset : u8 { Fire = 0, Smoke, Sparks, Magic, Rain, Custom };
enum class EmitterShape : u8 { Cone = 0, Sphere, Box };
enum class EmitterBlend : u8 { Additive = 0, Alpha };
enum class EmitterSprite : u8 { SoftDot = 0, Smoke, Flame, Star };

struct ParticleEmitterComponent {
    ParticlePreset preset = ParticlePreset::Custom; // the preset the fields came from
    u32            max_particles = 1000;
    f32            rate = 20.0f;          // particles per second
    u32            burst = 0;             // particles at the start of every cycle
    bool           playing = true;
    bool           loop = true;
    f32            duration = 0.0f;       // seconds; 0 = endless
    f32            lifetime_min = 1.0f;
    f32            lifetime_max = 1.5f;
    f32            speed_min = 1.0f;
    f32            speed_max = 2.0f;
    EmitterShape   shape = EmitterShape::Cone;
    f32            radius = 0.1f;         // Cone base / Sphere
    f32            cone_angle_deg = 15.0f;
    Vec3           box_half{ 0.5f };
    Vec3           direction{ 0.0f, 1.0f, 0.0f }; // emitter space
    Vec3           gravity{ 0.0f };       // world, m/s^2
    f32            drag = 0.0f;
    f32            turbulence = 0.0f;
    f32            size_start = 0.1f;     // diameter over life (m)
    f32            size_mid = 0.1f;
    f32            size_end = 0.1f;
    Vec4           color_start{ 1.0f };   // linear RGB + opacity over life
    Vec4           color_mid{ 1.0f };
    Vec4           color_end{ 1.0f, 1.0f, 1.0f, 0.0f };
    f32            intensity = 1.0f;      // multiplies the RGB (> 1 glows)
    EmitterBlend   blend = EmitterBlend::Additive;
    EmitterSprite  sprite = EmitterSprite::SoftDot;
    AssetId        texture;               // optional, replaces the sprite
    f32            stretch = 0.0f;        // streaks along the velocity
    f32            softness = 0.3f;       // soft fade against geometry (m)
    bool           local_space = false;
    bool           lit = false;
    bool           collision = false;     // screen-space (visible surfaces)
    f32            bounce = 0.4f;         // 0 = die on impact

    // Runtime, not saved: counters the renderer acts on when they increase.
    u32 burst_total = 0;
    u32 restart = 0;

    void emit_burst(u32 count) { burst_total += count; }
    void play() {
        ++restart;
        playing = true;
    }
    void stop() { playing = false; }

    AE_REFLECT(ParticleEmitterComponent, AE_FIELD(max_particles), AE_FIELD(rate))
};

} // namespace aether
