// shaders/renderer/tonemap.frag — exposure, bloom composite, ACES fitted, output encoding.
// Encoding rule (ADR-0002): apply_oetf = 1 for *Unorm targets (sRGB OETF in-shader),
// 0 for *Srgb (hardware encodes) and float targets (linear). Debug views bypass exposure,
// bloom and ACES. Reads the internal-resolution image with bilinear filtering, so the
// target extent may differ from the internal render resolution.
#version 460
#extension GL_GOOGLE_include_directive : require
#include "common/bindless.glsl"
#include "frame_data.glsl"
#include "color.glsl"

#ifdef AE_POST_FX
layout(buffer_reference, scalar, buffer_reference_align = 16) readonly buffer ExposureState { float scale; };
#define AE_POST_AUTO_EXPOSURE 1u
#define AE_POST_GRADING       2u
#endif

layout(push_constant, scalar) uniform TonemapPush {
    uint  color_tex;
    uint  bloom_tex;
    float exposure;
    float bloom_intensity;
    uint  debug_view;
    uint  apply_oetf;
    vec2  inv_target_size;
    float bloom_norm;
    uint  pad;
#ifdef AE_POST_FX
    ExposureState exposure_state;
    uint  post_flags;
    float contrast;
    float saturation;
    float vignette;
    vec3  white_balance;
    vec3  lift;
    vec3  inv_gamma;
    vec3  gain;
#endif
} pc;

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

void main() {
    vec2 uv = gl_FragCoord.xy * pc.inv_target_size;
    vec3 c = textureLod(AE_TEX2D(pc.color_tex), uv, 0.0).rgb;
    if (pc.debug_view == AE_DEBUG_OVERDRAW) {
        c = ae_heatmap(c.r / 16.0);
    } else if (pc.debug_view != AE_DEBUG_NONE) {
        c = clamp(c, 0.0, 1.0);
    } else {
        if (pc.bloom_tex != AE_INVALID_INDEX) {
            vec3 bloom = textureLod(AE_TEX2D(pc.bloom_tex), uv, 0.0).rgb * pc.bloom_norm;
            c = mix(c, bloom, pc.bloom_intensity);
        }
#ifdef AE_POST_FX
        float exposure = pc.exposure;
        if ((pc.post_flags & AE_POST_AUTO_EXPOSURE) != 0u) {
            exposure *= pc.exposure_state.scale;
        }
        c = max(c, vec3(0.0)) * exposure;
        bool grading = (pc.post_flags & AE_POST_GRADING) != 0u;
        if (grading) { // scene-referred: white balance, contrast around middle grey, saturation
            c *= pc.white_balance;
            c = 0.18 * pow(c / 0.18, vec3(pc.contrast));
            c = max(mix(vec3(ae_luminance(c)), c, pc.saturation), vec3(0.0));
        }
        c = ae_aces_fitted(c);
        if (grading) { // display-referred: lift / gamma / gain, then the vignette
            c = max(c + pc.lift * (1.0 - c), vec3(0.0)) * pc.gain;
            c = clamp(pow(c, pc.inv_gamma), 0.0, 1.0);
            vec2 d = (uv - 0.5) * 2.0;
            c *= 1.0 - pc.vignette * smoothstep(0.35, 1.45, length(d));
        }
#else
        c = ae_aces_fitted(max(c, vec3(0.0)) * pc.exposure);
#endif
    }
    if (pc.apply_oetf != 0u) {
        c = ae_linear_to_srgb(c);
        // +-0.5 LSB triangular-ish dither against 8-bit banding.
        c += (ae_ign(gl_FragCoord.xy) - 0.5) / 255.0;
    }
    out_color = vec4(c, 1.0);
}
