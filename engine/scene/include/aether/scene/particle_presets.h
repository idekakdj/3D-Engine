// aether/scene/particle_presets.h — the built-in particle effects (editor preset list, Lua,
// sample content). A preset replaces every authored field of the emitter; the runtime counters
// and `playing` are kept. Thread-safe (pure functions).
#pragma once

#include "aether/scene/components.h"

#include <array>
#include <string_view>

namespace aether {

inline constexpr std::array<const char*, 6> kParticlePresetNames = { "Fire", "Smoke", "Sparks", "Magic", "Rain", "Custom" };

inline void apply_particle_preset(ParticleEmitterComponent& c, ParticlePreset preset) {
    if (preset == ParticlePreset::Custom) {
        c.preset = preset; // keep whatever is there
        return;
    }
    ParticleEmitterComponent p;
    p.preset = preset;
    p.playing = c.playing;
    p.burst_total = c.burst_total;
    p.restart = c.restart;
    switch (preset) {
    case ParticlePreset::Fire:
        p.max_particles = 600;
        p.rate = 170.0f;
        p.lifetime_min = 0.5f;
        p.lifetime_max = 1.15f;
        p.speed_min = 0.7f;
        p.speed_max = 1.5f;
        p.radius = 0.22f;
        p.cone_angle_deg = 6.0f;
        p.gravity = Vec3(0.0f, 1.6f, 0.0f);
        p.drag = 0.6f;
        p.turbulence = 1.4f;
        p.size_start = 0.3f;
        p.size_mid = 0.25f;
        p.size_end = 0.06f;
        p.color_start = Vec4(1.0f, 0.5f, 0.12f, 0.42f);
        p.color_mid = Vec4(1.0f, 0.22f, 0.03f, 0.5f);
        p.color_end = Vec4(0.35f, 0.03f, 0.0f, 0.0f);
        p.intensity = 1.25f;
        p.sprite = EmitterSprite::Flame;
        break;
    case ParticlePreset::Smoke:
        p.max_particles = 400;
        p.rate = 28.0f;
        p.lifetime_min = 2.5f;
        p.lifetime_max = 4.0f;
        p.speed_min = 0.5f;
        p.speed_max = 0.8f;
        p.radius = 0.15f;
        p.cone_angle_deg = 12.0f;
        p.gravity = Vec3(0.05f, 0.18f, 0.0f);
        p.drag = 0.25f;
        p.turbulence = 0.35f;
        p.size_start = 0.3f;
        p.size_mid = 0.75f;
        p.size_end = 1.3f;
        p.color_start = Vec4(0.20f, 0.20f, 0.21f, 0.75f);
        p.color_mid = Vec4(0.34f, 0.34f, 0.36f, 0.5f);
        p.color_end = Vec4(0.5f, 0.5f, 0.52f, 0.0f);
        p.blend = EmitterBlend::Alpha;
        p.sprite = EmitterSprite::Smoke;
        p.lit = true;
        p.softness = 0.5f;
        break;
    case ParticlePreset::Sparks:
        p.max_particles = 600;
        p.rate = 130.0f;
        p.lifetime_min = 0.5f;
        p.lifetime_max = 1.3f;
        p.speed_min = 2.0f;
        p.speed_max = 4.5f;
        p.radius = 0.05f;
        p.cone_angle_deg = 38.0f;
        p.gravity = Vec3(0.0f, -7.0f, 0.0f);
        p.drag = 0.3f;
        p.size_start = 0.035f;
        p.size_mid = 0.03f;
        p.size_end = 0.012f;
        p.color_start = Vec4(1.0f, 0.82f, 0.45f, 1.0f);
        p.color_mid = Vec4(1.0f, 0.48f, 0.1f, 1.0f);
        p.color_end = Vec4(0.8f, 0.12f, 0.02f, 0.0f);
        p.intensity = 6.0f;
        p.stretch = 0.05f;
        p.softness = 0.05f;
        p.collision = true;
        p.bounce = 0.45f;
        break;
    case ParticlePreset::Magic:
        p.max_particles = 600;
        p.rate = 110.0f;
        p.lifetime_min = 0.9f;
        p.lifetime_max = 1.8f;
        p.speed_min = 0.1f;
        p.speed_max = 0.45f;
        p.shape = EmitterShape::Sphere;
        p.radius = 0.5f;
        p.gravity = Vec3(0.0f, 0.35f, 0.0f);
        p.drag = 0.8f;
        p.turbulence = 1.3f;
        p.size_start = 0.06f;
        p.size_mid = 0.17f;
        p.size_end = 0.02f;
        p.color_start = Vec4(0.15f, 0.75f, 1.0f, 0.0f);
        p.color_mid = Vec4(0.4f, 0.22f, 1.0f, 1.0f);
        p.color_end = Vec4(0.95f, 0.15f, 0.85f, 0.0f);
        p.intensity = 1.6f;
        p.sprite = EmitterSprite::Star;
        break;
    case ParticlePreset::Rain:
        p.max_particles = 3000;
        p.rate = 550.0f;
        p.lifetime_min = 0.8f;
        p.lifetime_max = 1.0f;
        p.speed_min = 6.0f;
        p.speed_max = 7.5f;
        p.shape = EmitterShape::Box;
        p.box_half = Vec3(0.8f, 0.1f, 0.8f);
        p.direction = Vec3(0.0f, -1.0f, 0.0f);
        p.cone_angle_deg = 2.0f;
        p.gravity = Vec3(0.0f, -3.0f, 0.0f);
        p.size_start = p.size_mid = p.size_end = 0.016f;
        p.color_start = p.color_mid = Vec4(0.55f, 0.68f, 0.9f, 0.6f);
        p.color_end = Vec4(0.55f, 0.68f, 0.9f, 0.45f);
        p.stretch = 0.045f;
        p.softness = 0.05f;
        p.collision = true;
        p.bounce = 0.0f;
        break;
    case ParticlePreset::Custom: break;
    }
    c = p;
}

} // namespace aether
