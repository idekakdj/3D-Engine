// shaders/renderer/frame_data.glsl — GLSL side of engine/renderer/src/gpu_data.h.
// Scalar block layout; every offset is pinned by static_asserts on the C++ side.
// Include after "common/bindless.glsl" (which enables the buffer_reference extensions).
#ifndef AE_FRAME_DATA_GLSL
#define AE_FRAME_DATA_GLSL

// Shared constants (the renderer injects these as defines; defaults keep files standalone).
#ifndef AE_CLUSTER_X
#define AE_CLUSTER_X 16
#endif
#ifndef AE_CLUSTER_Y
#define AE_CLUSTER_Y 9
#endif
#ifndef AE_CLUSTER_Z
#define AE_CLUSTER_Z 24
#endif
#ifndef AE_MAX_LIGHTS_PER_CLUSTER
#define AE_MAX_LIGHTS_PER_CLUSTER 128
#endif
#ifndef AE_MAX_CASCADES
#define AE_MAX_CASCADES 4
#endif

#define AE_PI 3.14159265358979

#define AE_LIGHT_DIRECTIONAL 0u
#define AE_LIGHT_POINT       1u
#define AE_LIGHT_SPOT        2u

#define AE_MATERIAL_MASKED       1u
#define AE_MATERIAL_TRANSLUCENT  2u
#define AE_MATERIAL_DOUBLE_SIDED 4u
#define AE_MATERIAL_TERRAIN      8u

#define AE_FRAME_SHADOWS 1u
#define AE_FRAME_IBL     2u

#define AE_PASS_SHADOW   1u
#define AE_PASS_OVERDRAW 2u
#define AE_PASS_INSTANCE_LIST 4u

// renderer::DebugView
#define AE_DEBUG_NONE             0u
#define AE_DEBUG_ALBEDO           1u
#define AE_DEBUG_NORMALS          2u
#define AE_DEBUG_ROUGHNESS        3u
#define AE_DEBUG_METALLIC         4u
#define AE_DEBUG_AO               5u
#define AE_DEBUG_EMISSIVE         6u
#define AE_DEBUG_LIGHT_COMPLEXITY 7u
#define AE_DEBUG_SHADOW_CASCADES  8u
#define AE_DEBUG_OVERDRAW         9u
#define AE_DEBUG_GI               10u
#define AE_DEBUG_REFLECTIONS      11u
#define AE_DEBUG_LOD              12u
#define AE_INSTANCE_LOD_SHIFT     4u // GpuInstance::flags bits 4..6, set for the LOD view

struct GpuInstance {
    mat4 model;
    vec4 normal_col0; // inverse-transpose(model) columns
    vec4 normal_col1;
    vec4 normal_col2;
    uint material;
    uint flags;
    uint joint_offset;
    uint joint_count;
};

struct GpuMaterial {
    vec4  base_color;
    vec3  emissive;
    float metallic;
    float roughness;
    float normal_scale;
    float occlusion_strength;
    float alpha_cutoff;
    uint  base_color_tex;
    uint  metallic_roughness_tex;
    uint  normal_tex;
    uint  occlusion_tex;
    uint  emissive_tex;
    uint  flags;
    uint  terrain; // index into FrameData::terrains (AE_MATERIAL_TERRAIN)
    uint  pad1;
};

// ADR-0024: terrain layer parameters (gpu_data.h GpuTerrain).
struct GpuTerrain {
    vec4  tint[4];    // rgb = linear factor of the layer texture, a = roughness
    vec4  average[4]; // linear albedo (captures)
    vec4  inv_tiling;
    vec2  weight_uv;  // scale, bias
    uint  weights_tex;
    uint  layers_tex;
    uint  noise_tex;
    uint  pad0;
    uint  pad1;
    uint  pad2;
};

struct GpuLight {
    vec3  position;
    float range;
    vec3  direction; // direction the light travels
    uint  type;
    vec3  color;     // color * intensity
    float spot_scale;
    float spot_offset;
    uint  shadow;
    uint  pad0;
    uint  pad1;
};

struct GpuLineVertex {
    vec3 position;
    uint color; // RGBA8, R in the low byte
};

struct GpuSkinVertex {
    uint joints01; // joint0 | joint1 << 16
    uint joints23;
    vec4 weights;
};

layout(buffer_reference, scalar, buffer_reference_align = 16) readonly buffer InstanceBuffer { GpuInstance items[]; };
layout(buffer_reference, scalar, buffer_reference_align = 4) readonly buffer DrawInstanceBuffer { uint items[]; };
layout(buffer_reference, scalar, buffer_reference_align = 16) readonly buffer MaterialBuffer { GpuMaterial items[]; };
layout(buffer_reference, scalar, buffer_reference_align = 16) readonly buffer TerrainBuffer { GpuTerrain items[]; };
layout(buffer_reference, scalar, buffer_reference_align = 16) readonly buffer LightBuffer { GpuLight items[]; };
layout(buffer_reference, scalar, buffer_reference_align = 16) readonly buffer JointBuffer { mat4 items[]; };
layout(buffer_reference, scalar, buffer_reference_align = 16) readonly buffer LineBuffer { GpuLineVertex items[]; };
layout(buffer_reference, scalar, buffer_reference_align = 8) readonly buffer SkinBuffer { GpuSkinVertex items[]; };

// align 16: the pointer itself is loaded from FrameData, and glslang derives that load's
// Aligned operand from the pointee's buffer_reference_align (must be >= 8 for a 64-bit pointer).
layout(buffer_reference, scalar, buffer_reference_align = 16) readonly buffer UserIdBuffer { uint items[]; };

// Local-light shadow views (gpu_data.h GpuSpotShadow): one per shadow-casting spot (ADR-0012),
// then 6 consecutive cube-face views per shadow-casting point light (ADR-0015).
struct GpuSpotShadow {
    mat4  view_proj;   // reverse-Z perspective from the light
    float texel_scale; // world size of one shadow texel per metre of distance from the light
    uint  layer;       // layer of the shadow array `map`
    uint  map;         // bindless sampler2DArray (depth, point clamp): the spot or the point map
    float pad1;
};
layout(buffer_reference, scalar, buffer_reference_align = 16) readonly buffer SpotShadowBuffer { GpuSpotShadow items[]; };

// ADR-0016 (gpu_data.h GpuGiProbe): irradiance/pi(n) = c.x + dot(c.yzw, n) per channel.
#define AE_GI_VIS_SIZE 8 // gpu_data.h kGiVisTexels
struct GpuGiProbe {
    vec4 r;
    vec4 g;
    vec4 b;
    vec4 meta; // x = back-face fraction, y = 1 once captured
    vec2 vis[AE_GI_VIS_SIZE * AE_GI_VIS_SIZE]; // octahedral (mean, mean squared) distance
};
layout(buffer_reference, scalar, buffer_reference_align = 16) buffer GiProbeBuffer { GpuGiProbe items[]; };

// gpu_data.h GpuGiVolume.
struct GpuGiVolume {
    GiProbeBuffer probes;
    vec3  min;
    float intensity;
    vec3  inv_spacing;
    float normal_bias;
    uvec3 counts;
    uint  visibility;
    uvec2 pad;
};
layout(buffer_reference, scalar, buffer_reference_align = 8) readonly buffer GiVolumeBuffer { GpuGiVolume items[]; };

// ADR-0017 (gpu_data.h GpuReflectionProbe).
struct GpuReflectionProbe {
    vec3  box_min;
    float intensity;
    vec3  box_max;
    float blend_distance;
    vec3  position;
    uint  cube;
    uint  mips;
    uint  pad0, pad1, pad2;
};
layout(buffer_reference, scalar, buffer_reference_align = 16) readonly buffer ReflectionProbeBuffer { GpuReflectionProbe items[]; };

layout(buffer_reference, scalar, buffer_reference_align = 4) buffer ClusterGrid { uint counts[]; };
layout(buffer_reference, scalar, buffer_reference_align = 4) buffer ClusterIndices { uint indices[]; };

layout(buffer_reference, scalar, buffer_reference_align = 16) readonly buffer FrameData {
    InstanceBuffer instances;
    MaterialBuffer materials;
    LightBuffer    lights;
    JointBuffer    joints;
    LineBuffer     lines;
    SkinBuffer     skin;
    mat4  view;
    mat4  proj;          // jittered, reverse-Z
    mat4  view_proj;     // jittered
    mat4  inv_view;
    mat4  inv_proj;      // jittered
    mat4  inv_view_proj; // jittered
    mat4  unjittered_view_proj;
    mat4  prev_view_proj;
    mat4  cascade_view_proj[AE_MAX_CASCADES];
    vec4  cascade_splits;
    vec4  cascade_texel_world;
    vec3  camera_pos;
    float near_z;
    vec2  viewport;
    vec2  inv_viewport;
    vec2  jitter_ndc;
    float far_z;
    float exposure;
    vec3  ambient;
    float ibl_intensity;
    uint  light_count;
    uint  directional_count;
    uint  shadow_map;
    uint  cascade_count;
    uint  irradiance_map;
    uint  prefiltered_map;
    uint  brdf_lut;
    uint  prefiltered_mips;
    uint  skybox_map;
    float skybox_lod;
    uint  debug_view;
    uint  flags;
    uint  cluster_x;
    uint  cluster_y;
    uint  cluster_z;
    float cluster_z_scale;
    float cluster_z_bias;
    uint  cluster_tile_w;
    uint  cluster_tile_h;
    uint  frame_index;
    float shadow_distance;
    float shadow_fade_start;
    float shadow_normal_bias;
    float cascade_blend;
    UserIdBuffer user_ids; // RenderMeshInstance::user_id, written on pick frames only
    SpotShadowBuffer spot_shadows; // ADR-0012
    uint  spot_shadow_map;         // sampler2DArray (depth, point clamp; gathered + compared in-shader)
    uint  spot_shadow_count;       // GpuSpotShadow entries (spot views + point faces)
    GiVolumeBuffer gi_volumes;     // ADR-0016: smallest box first
    uint  gi_volume_count;         // 0 = off
    float ssr_max_roughness;
    uint  gi_pad[10];
    ReflectionProbeBuffer reflection_probes; // ADR-0017 (count 0 = none)
    uint  reflection_probe_count;
    uint  reflection_pad;
    DrawInstanceBuffer draw_instances; // instance indices of instanced draws (AE_PASS_INSTANCE_LIST)
    TerrainBuffer terrains; // ADR-0024
    vec3  fog_color;        // ADR-0024: height fog
    float fog_density;
    vec3  fog_sun_color;
    float fog_sun_exponent;
    vec3  fog_sun_dir;
    float fog_height_falloff;
    float fog_height;
    float fog_start;
    float fog_max_opacity;
    uint  fog_on;
};

vec3 ae_safe_normalize(vec3 v) { return v * inversesqrt(max(dot(v, v), 1e-12)); }

#endif // AE_FRAME_DATA_GLSL
