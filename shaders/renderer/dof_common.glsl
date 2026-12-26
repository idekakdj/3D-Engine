// shaders/renderer/dof_common.glsl — shared block and CoC of the depth-of-field shaders (ADR-0024).
// CoC = blur radius in HALF-resolution pixels, negative in front of the focus distance.
#include "frame_data.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(push_constant, scalar) uniform DofPush {
    FrameData frame;
    uint  color_tex;
    uint  depth_tex;
    uint  half_tex;
    uint  tile_tex;
    uint  far_tex;
    uint  near_tex;
    uint  out_img;
    uint  out_img2;
    uvec2 size;
    float focus;
    float aperture_px;
    float max_px;
    uint  mode;
} pc;

// `d` = reverse-Z depth at `uv`; 0 (sky) counts as infinitely far.
float ae_coc(float d, vec2 uv) {
    float z = 1e6;
    if (d > 0.0) {
        vec4 p = pc.frame.inv_proj * vec4(uv * 2.0 - 1.0, d, 1.0);
        z = max(-p.z / p.w, 1e-3);
    }
    return clamp(pc.aperture_px * (1.0 - pc.focus / z), -pc.max_px, pc.max_px);
}
