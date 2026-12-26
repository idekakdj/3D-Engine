// post_math.cpp — see post_math.h.
#include "post_math.h"

#include <algorithm>
#include <cmath>

namespace aether::renderer {

u32 exposure_bin(f32 luminance) {
    if (!(luminance > 1e-4f)) {
        return 0;
    }
    const f32 t = (std::log2(luminance) - kExposureMinLog) / (kExposureMaxLog - kExposureMinLog);
    return 1u + static_cast<u32>(std::clamp(t, 0.0f, 1.0f) * static_cast<f32>(kExposureBins - 2) + 0.5f);
}

f32 exposure_bin_log(u32 bin) {
    const f32 t = bin == 0 ? 0.0f : static_cast<f32>(bin - 1) / static_cast<f32>(kExposureBins - 2);
    return kExposureMinLog + t * (kExposureMaxLog - kExposureMinLog);
}

f32 histogram_average_log(std::span<const u32> bins, f32 low, f32 high) {
    f32 total = 0.0f;
    for (const u32 n : bins) {
        total += static_cast<f32>(n);
    }
    const f32 lo = total * std::clamp(low, 0.0f, 1.0f);
    const f32 hi = total * std::clamp(high, std::clamp(low, 0.0f, 1.0f), 1.0f);
    f32       seen = 0.0f, sum = 0.0f, weight = 0.0f;
    for (u32 i = 0; i < bins.size(); ++i) {
        const f32 n = static_cast<f32>(bins[i]);
        const f32 take = std::max(0.0f, std::min(seen + n, hi) - std::max(seen, lo));
        sum += take * exposure_bin_log(i);
        weight += take;
        seen += n;
    }
    return weight > 0.0f ? sum / weight : std::log2(kMiddleGrey);
}

f32 exposure_target_ev(f32 average_log, f32 min_ev, f32 max_ev) {
    return std::clamp(average_log - std::log2(kMiddleGrey), min_ev, std::max(min_ev, max_ev));
}

f32 adapt_ev(f32 current, f32 target, f32 blend_up, f32 blend_down) {
    return current + (target - current) * (target > current ? blend_up : blend_down);
}

f32 adapt_blend(f32 delta_time, f32 speed) {
    return 1.0f - std::exp(-std::max(delta_time, 0.0f) * std::max(speed, 0.0f));
}

f32 fog_opacity(const PostProcessSettings& s, const Vec3& camera, const Vec3& point) {
    const Vec3 ray = point - camera;
    const f32  dist = std::max(glm::length(ray), 1e-4f);
    const Vec3 dir = ray / dist;
    const f32  len = std::max(dist - s.fog_start, 0.0f);
    const f32  y0 = camera.y + dir.y * std::min(s.fog_start, dist);
    const f32  d0 = s.fog_density * std::exp(std::clamp(-s.fog_height_falloff * (y0 - s.fog_height), -40.0f, 40.0f));
    const f32  h = s.fog_height_falloff * dir.y * len;
    const f32  line = std::abs(h) > 1e-4f ? (1.0f - std::exp(std::min(-h, 40.0f))) / h : 1.0f;
    return std::min(1.0f - std::exp(-d0 * len * line), std::clamp(s.fog_max_opacity, 0.0f, 1.0f));
}

f32 circle_of_confusion(f32 depth, f32 focus, f32 aperture_px, f32 max_px) {
    return std::clamp(aperture_px * (1.0f - focus / std::max(depth, 1e-3f)), -max_px, max_px);
}

Vec3 white_balance(f32 temperature, f32 tint) {
    const f32  t = std::clamp(temperature, -1.0f, 1.0f), m = std::clamp(tint, -1.0f, 1.0f);
    const Vec3 c(1.0f + 0.25f * t, 1.0f - 0.2f * m, 1.0f - 0.25f * t);
    return c / glm::dot(c, Vec3(0.2126f, 0.7152f, 0.0722f));
}

TonemapPostPush make_tonemap_post(const PostProcessSettings& s) {
    TonemapPostPush p;
    p.flags = (s.auto_exposure ? kPostFlagAutoExposure : 0u) | (s.color_grading ? kPostFlagGrading : 0u);
    if (s.color_grading) {
        p.contrast = std::clamp(s.contrast, 0.25f, 4.0f);
        p.saturation = std::clamp(s.saturation, 0.0f, 4.0f);
        p.vignette = std::clamp(s.vignette, 0.0f, 1.0f);
        p.white_balance = white_balance(s.temperature, s.tint);
        p.lift = glm::clamp(s.lift, Vec3(-1.0f), Vec3(1.0f));
        p.inv_gamma = Vec3(1.0f) / glm::clamp(s.gamma, Vec3(0.1f), Vec3(10.0f));
        p.gain = glm::clamp(s.gain, Vec3(0.0f), Vec3(8.0f));
    }
    return p;
}

} // namespace aether::renderer
