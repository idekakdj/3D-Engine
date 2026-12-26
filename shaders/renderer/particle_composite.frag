// shaders/renderer/particle_composite.frag — the scene colour with the alpha-blended particles
// resolved over it (weighted blended OIT); additive particles are drawn on top afterwards.
#version 460
#extension GL_GOOGLE_include_directive : require
#include "common/bindless.glsl"

layout(push_constant, scalar) uniform ParticleCompositePush {
    uint scene_tex;
    uint accum_tex;  // AE_INVALID_INDEX: no alpha particles this frame
    uint weight_tex;
} pc;

layout(location = 0) out vec4 out_color;

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec3  c = texelFetch(AE_TEX2D(pc.scene_tex), p, 0).rgb;
    if (pc.accum_tex != AE_INVALID_INDEX) {
        vec4  accum = texelFetch(AE_TEX2D(pc.accum_tex), p, 0); // rgb = sum, a = revealage
        float weight = texelFetch(AE_TEX2D(pc.weight_tex), p, 0).r;
        c = mix(accum.rgb / max(weight, 1e-5), c, clamp(accum.a, 0.0, 1.0));
    }
    out_color = vec4(c, 1.0);
}
