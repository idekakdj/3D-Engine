// aether/renderer/renderer.h — the renderer's public API.
//
// FROZEN CONTRACT (ADR-0002). The renderer:
//   * owns every GPU upload and every renderer resource (meshes, textures, materials, IBL)
//   * consumes one RenderScene per frame and never reads the ECS or the asset system
//   * records into a caller-provided rhi::CommandList and writes the final, tonemapped,
//     display-encoded image into a caller-provided RenderTarget (swapchain or offscreen)
// Depends only on core + rhi. The gameplay bridge converts assets -> *Upload structs.
#pragma once

#include "aether/core/error.h"
#include "aether/core/geometry.h"
#include "aether/core/math.h"
#include "aether/core/types.h"
#include "aether/renderer/render_scene.h"
#include "aether/rhi/device.h"

#include <array>
#include <memory>
#include <optional>
#include <string>

namespace aether::renderer {

// ---------------------------------------------------------------------------
// Upload descriptors. Spans are read only during the call (renderer copies to GPU).
// ---------------------------------------------------------------------------
struct MeshUpload {
    Span<const Vertex>     vertices;
    Span<const SkinVertex> skin;      // empty, or same count as vertices
    Span<const u32>        indices;
    Span<const Submesh>    submeshes; // empty => one submesh covering all indices
    AABB                   bounds{};
    std::string            debug_name;
    // Levels of detail (additive; empty = none). `lods` is grouped by submesh (ascending),
    // finest first; ranges index into lod_indices. See SubmeshLod (core/geometry.h).
    Span<const u32>        lod_indices;
    Span<const SubmeshLod> lods;
};

struct TextureUpload {
    rhi::Format format = rhi::Format::RGBA8Srgb; // RGBA8Srgb | RGBA8Unorm | RGBA16F | RGBA32F
    u32         width = 0;
    u32         height = 0;
    u32         array_layers = 1;  // 6 for cubemaps
    bool        cubemap = false;
    bool        generate_mips = true;
    // ADR-0009 (additive): number of mips present in `pixels` (all layers of mip 0, then all
    // layers of mip 1, ...; tightly packed, BCn in 4x4 blocks). > 1 disables generate_mips.
    // Block-compressed formats (BC1/BC3/BC5/BC7) must supply every mip they want.
    u32         mip_levels = 1;
    ByteSpan    pixels;            // mip 0, all layers, tightly packed
    std::string debug_name;
};

enum class BlendMode : u8 { Opaque = 0, Masked, Translucent };

// ADR-0024 (additive): a terrain surface. The forward pass blends four tiling layers per pixel
// instead of reading base_color_tex; GI / reflection captures use the layers' average colours.
struct TerrainSurface {
    TextureHandle weights; // RGBA8Unorm: weight of layer 0..3, one texel per height sample
    TextureHandle layers;  // RGBA8Srgb, 4 array layers: the tiling layer textures (with mips)
    TextureHandle noise;   // RGBA8Unorm tiling noise: ragged layer borders and macro variation
    std::array<Vec4, 4> tint{};    // rgb = linear factor of the layer texture, a = roughness
    std::array<Vec3, 4> average{}; // linear albedo of each tinted layer (captures)
    Vec4 inv_tiling{ 1.0f };       // repeats per metre of each layer (terrain-local X/Z)
    Vec2 weight_uv{ 1.0f, 0.0f };  // scale and bias from the mesh's uv0 to the weight map
};

struct MaterialDesc {
    Vec4          base_color{ 1.0f };
    Vec3          emissive{ 0.0f };
    f32           metallic = 1.0f;
    f32           roughness = 1.0f;
    f32           normal_scale = 1.0f;
    f32           occlusion_strength = 1.0f;
    f32           alpha_cutoff = 0.5f;
    BlendMode     blend = BlendMode::Opaque;
    bool          double_sided = false;
    TextureHandle base_color_tex;         // invalid handle => factor only
    TextureHandle metallic_roughness_tex;
    TextureHandle normal_tex;
    TextureHandle occlusion_tex;
    TextureHandle emissive_tex;
    std::string   debug_name;
    // Set = terrain shading (opaque, single-sided, unskinned meshes; instance translation = origin).
    std::optional<TerrainSurface> terrain;
};

// Equirectangular HDR environment. The renderer derives the skybox cubemap, diffuse
// irradiance, specular prefiltered mips and the BRDF LUT on the GPU.
struct EnvironmentUpload {
    u32             width = 0;
    u32             height = 0;
    Span<const f32> rgba32f;      // width*height*4 floats
    std::string     debug_name;
};

// ---------------------------------------------------------------------------
// Output target for render().
// ---------------------------------------------------------------------------
struct RenderTarget {
    rhi::TextureHandle texture;   // swapchain backbuffer or an offscreen color texture
    rhi::Format        format = rhi::Format::BGRA8Unorm;
    UVec2              extent{ 0, 0 };
    // State the texture is in when render() starts, and the state render() must leave
    // it in. Swapchain: Undefined -> ColorAttachment (so ImGui can draw on top; the
    // device performs ColorAttachment -> Present in end_frame). Editor viewport
    // texture: Undefined -> ShaderRead (sampled by ImGui).
    rhi::ResourceState initial_state = rhi::ResourceState::Undefined;
    rhi::ResourceState final_state   = rhi::ResourceState::ColorAttachment;
};
// Encoding rule (ADR-0002): if `format` is a *Unorm format the final pass applies the
// sRGB OETF in-shader; if it is a *Srgb format the hardware encodes and the shader must not.

enum class DebugView : u8 {
    None = 0, Albedo, Normals, Roughness, Metallic, AmbientOcclusion, Emissive,
    LightComplexity, ShadowCascades, Overdraw,
    GlobalIllumination, // ADR-0016: indirect diffuse irradiance only (white surfaces)
    Reflections,        // ADR-0017: the environment / probe reflection only (mirror-like surfaces)
    Lod,                // the level of detail each mesh is drawn with, as a colour
};

struct RendererSettings {
    bool      shadows = true;
    u32       shadow_map_size = 2048;
    u32       shadow_cascades = 4;
    f32       shadow_distance = 150.0f;
    bool      ssao = true;
    bool      bloom = true;
    f32       bloom_intensity = 0.04f;
    bool      taa = true;
    bool      ibl = true;
    bool      draw_debug_lines = true;
    bool      frustum_culling = true;
    // ADR-0009 (additive): GPU-driven path (compute culling + indirect draws) and two-phase
    // Hi-Z occlusion culling. Each falls back to the CPU path when unsupported/disabled.
    bool      gpu_culling = true;
    bool      occlusion_culling = true;
    DebugView debug_view = DebugView::None;
    // ADR-0012 (additive): shadows for spot lights with cast_shadows (perspective shadow maps in one
    // depth array, gathered + compared in-shader, so they also work where `shadows` - the cascaded
    // sun shadows - is off for driver reasons). The nearest max_spot_shadows (<= 8) spots whose
    // cone reaches the view get one.
    bool      spot_shadows = true;
    u32       spot_shadow_map_size = 1024;
    u32       max_spot_shadows = 4;
    // ADR-0015 (additive): shadows for point lights with cast_shadows - six perspective views (a
    // cube) per light in a second depth array, sampled like the spot maps. The nearest
    // max_point_shadows (<= 4) point lights whose range reaches the view get one.
    bool      point_shadows = true;
    u32       point_shadow_map_size = 512; // per cube face
    u32       max_point_shadows = 2;
    // ADR-0016 (additive): dynamic GI from RenderScene::gi. gi_probes_per_frame probes (<= 64) are
    // re-captured per frame (6 faces of gi_capture_size^2 texels each, 8..64): a volume of N probes
    // refreshes every N / gi_probes_per_frame frames and gains one light bounce per refresh.
    bool      gi = true;
    u32       gi_probes_per_frame = 8;
    u32       gi_capture_size = 16;
    // Each probe also keeps the mean and mean squared distance it sees per direction (octahedral
    // map); a Chebyshev test then weighs out probes hidden from the shaded point, so light no longer
    // passes thin walls. false = the plain ADR-0016 weighting.
    bool      gi_visibility = true;
    // Screen-space reflections (also switched on by PostProcessSettings::screen_space_reflections):
    // half-resolution march against the depth buffer, colour from the previous frame, on opaque
    // surfaces rougher than ssr_max_roughness not at all. Misses and the screen border fall back to
    // the reflection probe / sky. Normal maps do not bend these reflections.
    bool      ssr = false;
    f32       ssr_max_roughness = 0.4f;
    // ADR-0017 (additive): reflection capture probes from RenderScene::reflection_probes. A probe is
    // captured (6 faces of reflection_probe_size^2, 32..512, + prefiltering) when it is new or moved;
    // with reflection_realtime one probe per frame is also re-captured round-robin, so moving objects
    // show up in reflections.
    bool      reflection_probes = true;
    u32       reflection_probe_size = 128;
    bool      reflection_realtime = true;
    // ADR-0010 (additive): draw static meshes of the GPU-driven path as meshlets through task +
    // mesh shaders (per-meshlet frustum + backface-cone culling). Needs gpu_culling and
    // DeviceFeatures::mesh_shaders; otherwise the indexed indirect path is used.
    bool      mesh_shading = true;
    // Skip unchanged work (additive). shadow_caching keeps a spot / point shadow map until its light
    // or a caster within the light's range changes (skinned casters: re-rendered every frame).
    bool      shadow_caching = true;
    // GI: after gi_converge_refreshes full refreshes of the volume with unchanged lights, environment,
    // instances and settings, only gi_idle_probes_per_frame probes (0 = none) are re-captured per
    // frame; any change restores gi_probes_per_frame. 0 refreshes = never slow down. Camera motion is
    // not a change (the trickle tracks the camera-fitted sun cascades and shadow-light selection).
    u32       gi_converge_refreshes = 16;
    u32       gi_idle_probes_per_frame = 1;
    // Realtime reflections, likewise: after reflection_converge_captures captures of every probe with
    // nothing changed (and GI converged) one probe is re-captured every reflection_idle_interval
    // frames (0 = none). 0 captures = never slow down.
    u32       reflection_converge_captures = 16;
    u32       reflection_idle_interval = 60;
    // Levels of detail (additive). Each view draws the coarsest LOD whose simplification error
    // projects to at most lod_pixel_error * 2^lod_bias pixels of that view (main view), with
    // coarser multiples for shadow maps, reflection and GI captures. Shadow views measure from
    // the light, never the camera.
    bool      lod = true;
    f32       lod_pixel_error = 1.0f;
    f32       lod_bias = 0.0f; // > 0 coarser, < 0 finer
};

struct RendererStats {
    u32 instances_submitted = 0;
    u32 instances_visible = 0;
    u32 draw_calls = 0;
    u32 lights = 0;
    u32 triangles = 0;
    f64 cpu_record_ms = 0.0;
    // ADR-0009 (additive): GPU-driven statistics (read back with a frames-in-flight delay).
    u32 instances_gpu_frustum_culled = 0;
    u32 instances_gpu_occlusion_culled = 0;
    // ADR-0010: GPU-driven candidates drawn as meshlets this frame (0 when mesh shading is off).
    u32 meshlet_instances = 0;
    // ADR-0012: spot shadow maps in use this frame.
    u32 spot_shadow_maps = 0;
    // ADR-0015: point lights with a (6-face) shadow map this frame.
    u32 point_shadow_maps = 0;
    // ADR-0016: GI volumes in use, their probes, and probes re-captured this frame (the per-frame
    // budget is shared by the volumes).
    u32 gi_volumes = 0;
    u32 gi_probes = 0;
    u32 gi_probes_updated = 0;
    // ADR-0017: reflection probes in use / captured this frame.
    u32 reflection_probes = 0;
    u32 reflection_captures = 0;
    // Spot views + point faces (additive): rendered this frame / kept from an earlier frame.
    u32 shadow_maps_rendered = 0;
    u32 shadow_maps_cached = 0;
    // Particles (additive): emitters with live particles and the GPU slots they simulate.
    u32 particle_emitters = 0;
    u32 particle_slots = 0;
    // LOD (additive): `triangles` had every mesh been drawn at LOD 0.
    u32 triangles_full = 0;
    // ADR-0024 (additive): render-graph passes of the frame.
    u32 render_passes = 0;
};

struct RendererDesc {
    rhi::Device* device = nullptr;
    UVec2        output_size{ 1280, 720 }; // internal render resolution (resizable)
};

class Renderer {
public:
    static Result<std::unique_ptr<Renderer>> create(const RendererDesc& desc);
    virtual ~Renderer() = default;

    // ---- resources (main thread) ----
    virtual MeshHandle     register_mesh(const MeshUpload&) = 0;
    virtual TextureHandle  register_texture(const TextureUpload&) = 0;
    virtual MaterialHandle register_material(const MaterialDesc&) = 0;
    virtual EnvHandle      register_environment(const EnvironmentUpload&) = 0;
    virtual void           update_material(MaterialHandle, const MaterialDesc&) = 0;

    // Destruction is deferred internally until the GPU no longer uses the resource.
    virtual void release(MeshHandle) = 0;
    virtual void release(TextureHandle) = 0;
    virtual void release(MaterialHandle) = 0;
    virtual void release(EnvHandle) = 0;

    // ---- frame ----
    // Record the whole frame for `scene` into `cmd`, writing to `target`. Must be called
    // between Device::begin_frame() and Device::end_frame(), outside any rendering scope.
    virtual void render(const RenderScene& scene, rhi::CommandList& cmd,
                        const RenderTarget& target) = 0;

    // Internal render resolution (e.g. editor viewport panel size). Cheap if unchanged.
    virtual void resize(UVec2 output_size) = 0;

    // Recompile all shaders from disk (hot reload). Keeps old pipelines on failure.
    virtual Result<void> reload_shaders() = 0;

    // ---- picking (ADR-0009, additive; defaults keep existing implementations compiling) ----
    // Request the RenderMeshInstance::user_id under `pixel` (render-extent pixels, top-left
    // origin) of the NEXT render(). The result arrives asynchronously (frames-in-flight
    // latency): poll_pick() returns it once, then std::nullopt. 0 = nothing pickable there.
    virtual void               request_pick(UVec2 pixel) { (void)pixel; }
    virtual std::optional<u32> poll_pick() { return std::nullopt; }

    virtual RendererSettings&    settings() = 0;
    virtual const RendererStats& stats() const = 0;
};

} // namespace aether::renderer
