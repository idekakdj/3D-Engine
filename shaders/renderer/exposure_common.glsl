// shaders/renderer/exposure_common.glsl — shared block of the auto-exposure shaders (ADR-0023). The
// CPU mirror of the arithmetic is post_math.h.
#define AE_EXPOSURE_MIN_LOG (-12.0)
#define AE_EXPOSURE_MAX_LOG 12.0

layout(buffer_reference, scalar, buffer_reference_align = 16) buffer ExposureState {
    float scale;
    float ev;
    uint  pad0;
    uint  pad1;
    uint  bins[256];
};

layout(push_constant, scalar) uniform ExposurePush {
    ExposureState state;
    uint  color_tex;
    uint  reset;
    uvec2 size;
    float low;
    float high;
    float min_ev;
    float max_ev;
    float blend_up;
    float blend_down;
} pc;
