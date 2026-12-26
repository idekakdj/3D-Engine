// shaders/renderer/particle.vert — one camera-facing (or velocity-stretched) quad per living
// particle, instanced over the list the simulation built. Lit emitters get their ambient and sun
// light here, per vertex.
#version 460
#extension GL_GOOGLE_include_directive : require
#include "common/bindless.glsl"
#include "frame_data.glsl"
#include "gi.glsl"
#include "particle_common.glsl"

layout(push_constant, scalar) uniform ParticleDrawPush {
    FrameData       frame;
    ParticleEmitter emitter;
    ParticleBuffer  particles;
    ParticleList    alive;
    uint            depth_tex;
} pc;

layout(location = 0) out vec4 v_color;
layout(location = 1) out vec2 v_uv;          // -1..1 across the sprite
layout(location = 2) out vec4 v_params;      // view depth, age 0..1, random, softness
layout(location = 3) out vec3 v_ambient;
layout(location = 4) out vec3 v_sun;
layout(location = 5) out vec3 v_sun_dir;     // towards the sun, in sprite space
layout(location = 6) flat out uvec2 v_sprite; // sprite, texture

vec4 over_life(vec4 a, vec4 b, vec4 c, float t) { return t < 0.5 ? mix(a, b, t * 2.0) : mix(b, c, t * 2.0 - 1.0); }

void main() {
    FrameData       frame = pc.frame;
    ParticleEmitter e = pc.emitter;
    uint            slot = pc.alive.items[gl_InstanceIndex];
    Particle        p = pc.particles.items[slot];
    bool            local = (e.flags & AE_PARTICLE_LOCAL) != 0u;

    float t = clamp(p.age / p.lifetime, 0.0, 1.0);
    uint  rng = ae_hash(slot ^ floatBitsToUint(p.lifetime));
    float rnd = ae_rand(rng);
    float size = max(over_life(vec4(e.size.x), vec4(e.size.y), vec4(e.size.z), t).x, 0.0) * (0.75 + 0.5 * ae_rand(rng));

    vec3 world = local ? (e.transform * vec4(p.position, 1.0)).xyz : p.position;
    vec3 velocity = local ? mat3(e.transform) * p.velocity : p.velocity;

    // Camera basis (the view matrix rows).
    vec3 right = vec3(frame.view[0][0], frame.view[1][0], frame.view[2][0]);
    vec3 up = vec3(frame.view[0][1], frame.view[1][1], frame.view[2][1]);
    vec3 back = vec3(frame.view[0][2], frame.view[1][2], frame.view[2][2]);

    const vec2 corners[4] = vec2[](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(-1.0, 1.0), vec2(1.0, 1.0));
    vec2 c = corners[gl_VertexIndex & 3];

    vec3 ax = right;
    vec3 ay = up;
    float half_x = size * 0.5;
    float half_y = size * 0.5;
    if (e.stretch > 0.0) {
        vec3 along = velocity - back * dot(velocity, back); // velocity in the view plane
        float len = length(along);
        if (len > 1e-4) {
            ay = along / len;
            ax = cross(ay, back);
            half_y += len * e.stretch * 0.5;
        }
    } else if (e.sprite != AE_PARTICLE_SPRITE_SOFT) {
        // A random initial angle and a slow spin.
        float a = rnd * 2.0 * AE_PI + (ae_rand(rng) - 0.5) * 2.0 * p.age;
        ax = right * cos(a) + up * sin(a);
        ay = up * cos(a) - right * sin(a);
    }
    vec3 position = world + ax * (c.x * half_x) + ay * (c.y * half_y);

    vec4 color = over_life(e.color_start, e.color_mid, e.color_end, t);

    v_ambient = vec3(1.0);
    v_sun = vec3(0.0);
    v_sun_dir = vec3(0.0, 1.0, 0.0);
    if ((e.flags & AE_PARTICLE_LIT) != 0u) {
        vec3 ambient = frame.irradiance_map != AE_INVALID_INDEX
                           ? textureLod(AE_TEXCUBE(frame.irradiance_map), vec3(0.0, 1.0, 0.0), 0.0).rgb * frame.ibl_intensity
                           : frame.ambient;
        float gi_weight;
        vec3  gi = ae_gi_irradiance(frame, world, vec3(0.0, 1.0, 0.0), vec3(0.0, 1.0, 0.0),
                                  vec3(0.0, 1.0, 0.0), gi_weight);
        v_ambient = mix(ambient, gi, gi_weight);
        if (frame.directional_count > 0u) {
            GpuLight sun = frame.lights.items[0]; // directional lights come first; no particle shadows
            v_sun = sun.color / AE_PI;
            vec3 l = -ae_safe_normalize(sun.direction);
            v_sun_dir = vec3(dot(l, ax), dot(l, ay), dot(l, back));
        }
    }

    v_color = color;
    v_uv = c;
    v_params = vec4(-(frame.view * vec4(position, 1.0)).z, t, rnd, e.softness);
    v_sprite = uvec2(e.sprite, e.texture);
    // Unjittered: particles are composited after TAA.
    gl_Position = frame.unjittered_view_proj * vec4(position, 1.0);
}
