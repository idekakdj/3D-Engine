// post_fields.h — the named fields of renderer::PostProcessSettings, shared by the scene codec and the
// `post` script table so that the two cannot drift. Private header.
#pragma once

#include "aether/renderer/render_scene.h"

#include <array>

namespace aether::gameplay {

struct PostField {
    const char* name;
    bool renderer::PostProcessSettings::*flag   = nullptr; // exactly one of the three is set
    f32 renderer::PostProcessSettings::*number  = nullptr;
    Vec3 renderer::PostProcessSettings::*vector = nullptr;
};

[[nodiscard]] inline const auto& post_fields() {
    using P = renderer::PostProcessSettings;
    static const auto fields = [] {
        auto b = [](const char* n, bool P::*m) { return PostField{ n, m, nullptr, nullptr }; };
        auto f = [](const char* n, f32 P::*m) { return PostField{ n, nullptr, m, nullptr }; };
        auto v = [](const char* n, Vec3 P::*m) { return PostField{ n, nullptr, nullptr, m }; };
        return std::array{
            b("auto_exposure", &P::auto_exposure), f("min_ev", &P::min_ev), f("max_ev", &P::max_ev),
            f("speed_up", &P::speed_up), f("speed_down", &P::speed_down), f("low_percentile", &P::low_percentile),
            f("high_percentile", &P::high_percentile),
            b("fog", &P::fog), v("fog_color", &P::fog_color), f("fog_density", &P::fog_density),
            f("fog_height", &P::fog_height), f("fog_height_falloff", &P::fog_height_falloff),
            f("fog_start", &P::fog_start), f("fog_max_opacity", &P::fog_max_opacity),
            v("fog_sun_color", &P::fog_sun_color), f("fog_sun_intensity", &P::fog_sun_intensity),
            f("fog_sun_exponent", &P::fog_sun_exponent),
            b("color_grading", &P::color_grading), f("exposure_compensation", &P::exposure_compensation),
            f("contrast", &P::contrast), f("saturation", &P::saturation), f("temperature", &P::temperature),
            f("tint", &P::tint), v("lift", &P::lift), v("gamma", &P::gamma), v("gain", &P::gain),
            f("vignette", &P::vignette),
            b("depth_of_field", &P::depth_of_field), f("focus_distance", &P::focus_distance),
            f("aperture", &P::aperture), f("max_blur", &P::max_blur),
            b("screen_space_reflections", &P::screen_space_reflections),
        };
    }();
    return fields;
}

} // namespace aether::gameplay
