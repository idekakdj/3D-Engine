// shaders/renderer/particle.frag — procedural (or textured) sprite, soft fade against the scene
// depth. Additive emitters add premultiplied light; with AE_PARTICLE_OIT (alpha blending) the
// fragment goes into a weighted blended order-independent transparency buffer, so neither
// particles nor emitters need sorting.
#version 460
#extension GL_GOOGLE_include_directive : require
#include "common/bindless.glsl"
#include "frame_data.glsl"
#include "particle_common.glsl"
#include "fog.glsl"

layout(push_constant, scalar) uniform ParticleDrawPush {
    FrameData       frame;
    ParticleEmitter emitter;
    ParticleBuffer  particles;
    ParticleList    alive;
    uint            depth_tex;
} pc;

layout(location = 0) in vec4 v_color;
layout(location = 1) in vec2 v_uv;
layout(location = 2) in vec4 v_params;
layout(location = 3) in vec3 v_ambient;
layout(location = 4) in vec3 v_sun;
layout(location = 5) in vec3 v_sun_dir;
layout(location = 6) flat in uvec2 v_sprite;

layout(location = 0) out vec4 out_color;
#ifdef AE_PARTICLE_OIT
layout(location = 1) out vec4 out_weight;
#endif

float value_noise(vec2 p) {
    vec2  i = floor(p);
    vec2  f = p - i;
    uvec2 u = uvec2(ivec2(i) + 1024);
    f = f * f * (3.0 - 2.0 * f);
    float a = float(ae_hash(u.x + 57u * u.y) >> 8);
    float b = float(ae_hash(u.x + 1u + 57u * u.y) >> 8);
    float c = float(ae_hash(u.x + 57u * (u.y + 1u)) >> 8);
    float d = float(ae_hash(u.x + 1u + 57u * (u.y + 1u)) >> 8);
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y) * (1.0 / 16777216.0);
}

float fbm(vec2 p) { return value_noise(p) * 0.57 + value_noise(p * 2.03) * 0.29 + value_noise(p * 4.01) * 0.14; }

// Opacity of the built-in sprites.
float sprite_alpha(uint sprite) {
    float r = length(v_uv);
    if (r >= 1.0) {
        return 0.0;
    }
    float disc = 1.0 - smoothstep(0.0, 1.0, r);
    if (sprite == AE_PARTICLE_SPRITE_SMOKE) {
        float n = fbm(v_uv * 2.2 + v_params.z * 37.0);
        return smoothstep(1.0, 0.25, r) * smoothstep(0.2, 0.75, n + (1.0 - r) * 0.35);
    }
    if (sprite == AE_PARTICLE_SPRITE_FLAME) {
        // Noise eats into the blob as the particle ages: licking tongues instead of round dots.
        float n = fbm(v_uv * vec2(2.6, 1.9) + v_params.z * 41.0 - vec2(0.0, v_params.y * 2.5));
        float erode = mix(0.15, 0.65, v_params.y);
        return smoothstep(erode - 0.15, erode + 0.35, n + (1.0 - r) * 0.55 - 0.2) * smoothstep(1.0, 0.35, r);
    }
    if (sprite == AE_PARTICLE_SPRITE_STAR) {
        vec2  a = abs(v_uv);
        float rays = max(1.0 - smoothstep(0.0, 0.09, a.x), 0.0) * (1.0 - a.y) + max(1.0 - smoothstep(0.0, 0.09, a.y), 0.0) * (1.0 - a.x);
        return clamp(rays + disc * disc * disc * 1.3, 0.0, 1.0);
    }
    return disc * disc * (3.0 - 2.0 * disc);
}

void main() {
    FrameData frame = pc.frame;
    vec4 color = v_color;
    if (v_sprite.y != AE_INVALID_INDEX) {
        color *= texture(AE_TEX2D(v_sprite.y), v_uv * vec2(0.5, -0.5) + 0.5);
    } else {
        color.a *= sprite_alpha(v_sprite.x);
    }

    // Soft particles: fade out towards the scene behind (and before reaching the near plane).
    float z = v_params.x;
    float softness = max(v_params.w, 1e-3);
    if (pc.depth_tex != AE_INVALID_INDEX) {
        float d = texelFetch(AE_TEX2D(pc.depth_tex), ivec2(gl_FragCoord.xy), 0).r;
        if (d > 0.0) {
            vec2 ndc = gl_FragCoord.xy * frame.inv_viewport * 2.0 - 1.0;
            vec4 p = frame.inv_proj * vec4(ndc, d, 1.0);
            color.a *= clamp((-p.z / p.w - z) / softness, 0.0, 1.0);
        }
    }
    color.a *= clamp((z - frame.near_z) / softness, 0.0, 1.0);
    if (color.a <= 0.002) {
        discard;
    }

    // Sun on a fake spherical normal (wrapped), plus ambient.
    if ((pc.emitter.flags & AE_PARTICLE_LIT) != 0u) {
        vec3  n = vec3(v_uv, sqrt(max(1.0 - dot(v_uv, v_uv), 0.0)));
        float wrap = clamp((dot(n, v_sun_dir) + 0.6) / 1.6, 0.0, 1.0);
        color.rgb *= v_ambient + v_sun * wrap;
    }

    if (frame.fog_on != 0u) {
        // The sprite's position from its view depth and this pixel.
        vec2  ndc = gl_FragCoord.xy * frame.inv_viewport * 2.0 - 1.0;
        vec4  q = frame.inv_proj * vec4(ndc, 1.0, 1.0);
        vec3  ray = q.xyz / q.w;
        vec3  world = (frame.inv_view * vec4(ray * (z / max(-ray.z, 1e-6)), 1.0)).xyz;
        vec4  fog = ae_fog(frame, world); // rgb = in-scattered colour, a = opacity
#ifdef AE_PARTICLE_OIT
        color.rgb = mix(color.rgb, fog.rgb, fog.a);
#else
        color.rgb *= 1.0 - fog.a; // additive light is only absorbed
#endif
    }

#ifdef AE_PARTICLE_OIT
    float a = clamp(color.a, 0.0, 1.0);
    // McGuire & Bavoil depth weight, kept small enough for RGBA16F with many layers.
    float w = clamp(1.0 / (0.02 + pow(z / 10.0, 3.0)), 0.05, 20.0);
    out_color = vec4(color.rgb * a * w, a);
    out_weight = vec4(a * w, 0.0, 0.0, a);
#else
    out_color = vec4(color.rgb * color.a, color.a);
#endif
}
