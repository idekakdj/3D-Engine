// shaders/renderer/fog.glsl — exponential height fog with sun in-scattering (ADR-0023). The CPU
// mirror is post_math.h fog_opacity(). Include after "frame_data.glsl".
#ifndef AE_FOG_GLSL
#define AE_FOG_GLSL

// Fog between the camera and `p`: rgb = the in-scattered colour, a = its share of the result.
vec4 ae_fog(FrameData frame, vec3 p) {
    vec3  ray = p - frame.camera_pos;
    float dist = max(length(ray), 1e-4);
    vec3  dir = ray / dist;
    float len = max(dist - frame.fog_start, 0.0);
    float y0 = frame.camera_pos.y + dir.y * min(frame.fog_start, dist);
    float d0 = frame.fog_density * exp(clamp(-frame.fog_height_falloff * (y0 - frame.fog_height), -40.0, 40.0));
    float h = frame.fog_height_falloff * dir.y * len;
    float line = abs(h) > 1e-4 ? (1.0 - exp(min(-h, 40.0))) / h : 1.0;
    float opacity = min(1.0 - exp(-d0 * len * line), frame.fog_max_opacity);
    float sun = pow(max(dot(dir, frame.fog_sun_dir), 0.0), frame.fog_sun_exponent);
    return vec4(mix(frame.fog_color, frame.fog_sun_color, sun), opacity);
}

vec3 ae_apply_fog(FrameData frame, vec3 color, vec3 p) {
    vec4 fog = ae_fog(frame, p);
    return mix(color, fog.rgb, fog.a);
}

#endif // AE_FOG_GLSL
