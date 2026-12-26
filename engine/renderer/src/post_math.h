// post_math.h — the CPU mirror of the post-effect shaders' arithmetic (ADR-0023): the exposure
// histogram, fog opacity, the depth-of-field blur radius and the grading constants. Private header.
#pragma once

#include "gpu_data.h"

#include "aether/renderer/render_scene.h"

#include <span>

namespace aether::renderer {

inline constexpr f32 kExposureMinLog = -12.0f; // log2 luminance of the first / last bin
inline constexpr f32 kExposureMaxLog = 12.0f;
inline constexpr f32 kMiddleGrey = 0.18f;

// Bin 0 holds (near) black; bins 1..255 are evenly spaced in log2 luminance.
[[nodiscard]] u32 exposure_bin(f32 luminance);
[[nodiscard]] f32 exposure_bin_log(u32 bin); // log2 luminance of the bin centre
// Mean log2 luminance of the pixels between the two percentiles of the histogram.
[[nodiscard]] f32 histogram_average_log(std::span<const u32> bins, f32 low, f32 high);
// The scene's EV relative to middle grey, clamped to the settings' range.
[[nodiscard]] f32 exposure_target_ev(f32 average_log, f32 min_ev, f32 max_ev);
// One adaptation step; `blend_up` when the scene got brighter.
[[nodiscard]] f32 adapt_ev(f32 current, f32 target, f32 blend_up, f32 blend_down);
[[nodiscard]] f32 adapt_blend(f32 delta_time, f32 speed); // 1 - exp(-dt * speed)

// Fog opacity along the ray from `camera` to `point` (shaders/renderer/fog.glsl).
[[nodiscard]] f32 fog_opacity(const PostProcessSettings& s, const Vec3& camera, const Vec3& point);

// Signed blur radius in pixels (negative = in front of the focus), clamped to +-max_px.
[[nodiscard]] f32 circle_of_confusion(f32 depth, f32 focus, f32 aperture_px, f32 max_px);

// Linear RGB multiplier of temperature / tint, keeping the luminance of white.
[[nodiscard]] Vec3 white_balance(f32 temperature, f32 tint);
// The tonemap push constants of the settings (flags and grading; `base` is left empty).
[[nodiscard]] TonemapPostPush make_tonemap_post(const PostProcessSettings& s);

} // namespace aether::renderer
