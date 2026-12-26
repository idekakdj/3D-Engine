// renderer_impl.h — the concrete Renderer (clustered forward+ over the render graph).
//
// Private header. Implementation is split across:
//   renderer_impl.cpp   : creation, resource registration/release, settings, reload
//   renderer_frame.cpp  : per-frame CPU work (culling, cascades, uploads) + graph passes
// Main thread only (render() fans culling out to the JobSystem internally).
//
// Frame-slot contract: render() must be called at most once per Device frame; per-frame
// GPU data is ring-buffered by (internal render counter % frames_in_flight), which is
// only safe if Device::begin_frame() waited for the slot's previous use.
#pragma once

#include "content_hash.h"
#include "frame_arena.h"
#include "geometry_arena.h"
#include "gpu_data.h"
#include "handle_pool.h"
#include "ibl.h"
#include "lod.h"
#include "meshlets.h"
#include "particles.h"
#include "pipelines.h"
#include "render_graph.h"
#include "render_math.h"
#include "shadow_math.h"

#include "aether/renderer/renderer.h"

#include <array>
#include <compare>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace aether::renderer {

class RendererImpl final : public Renderer {
public:
    RendererImpl(rhi::Device& device, UVec2 output_size);
    ~RendererImpl() override;

    Result<void> initialize();

    MeshHandle     register_mesh(const MeshUpload&) override;
    TextureHandle  register_texture(const TextureUpload&) override;
    MaterialHandle register_material(const MaterialDesc&) override;
    EnvHandle      register_environment(const EnvironmentUpload&) override;
    void           update_material(MaterialHandle, const MaterialDesc&) override;

    void release(MeshHandle) override;
    void release(TextureHandle) override;
    void release(MaterialHandle) override;
    void release(EnvHandle) override;

    void render(const RenderScene& scene, rhi::CommandList& cmd, const RenderTarget& target) override;
    void resize(UVec2 output_size) override;
    Result<void> reload_shaders() override;

    void               request_pick(UVec2 pixel) override;
    std::optional<u32> poll_pick() override;

    RendererSettings&    settings() override { return settings_; }
    const RendererStats& stats() const override { return stats_; }

private:
    // ---- resource records ----
    struct MeshRecord {
        GeometryAllocation   geo;
        std::vector<Submesh> submeshes;
        AABB                 bounds{};
        std::string          name;
        // ADR-0010: meshlets of a static mesh on mesh-shading devices (one buffer:
        // GpuMeshlet array, then the u32 word stream); ranges parallel to `submeshes`.
        rhi::BufferHandle          meshlet_buffer;
        u64                        meshlets_gpu = 0;
        u64                        meshlet_words_gpu = 0;
        std::vector<MeshletBuild::Range> meshlet_ranges;
        // LOD chains, parallel to `submeshes` (empty = no submesh has one), and their GPU copy.
        std::vector<LodTable> lods;
        rhi::BufferHandle     lod_buffer;
        u64                   lods_gpu = 0;
    };
    struct TextureRecord {
        rhi::TextureHandle    texture;
        rhi::DescriptorHandle descriptor;
    };
    struct MaterialRecord {
        MaterialDesc desc;
    };
    struct EnvRecord {
        EnvironmentMaps maps;
    };
    struct PendingRelease {
        u64                   frame = 0;
        std::function<void()> fn;
    };
    struct PersistentTexture {
        rhi::TextureHandle    texture;
        rhi::DescriptorHandle sampled;
        rhi::DescriptorHandle storage;
        rhi::ResourceState    state = rhi::ResourceState::Undefined;
        UVec2                 size{ 0 };
        u32                   layers = 1;
    };

    // ---- per-frame CPU data ----
    struct ViewSetup {
        Mat4    view{ 1.0f }, inv_view{ 1.0f };
        Mat4    proj{ 1.0f };            // jittered, reverse-Z
        Mat4    proj_unjittered{ 1.0f }; // reverse-Z
        Mat4    view_proj{ 1.0f }, inv_view_proj{ 1.0f }, inv_proj{ 1.0f };
        Mat4    unjittered_view_proj{ 1.0f };
        Vec3    camera_pos{ 0.0f };
        Vec3    forward{ 0.0f, 0.0f, -1.0f };
        f32     near_z = 0.1f, far_z = 1000.0f;
        Vec2    jitter_ndc{ 0.0f };
        Frustum frustum{};
    };
    struct ResolvedInstance {
        u32  first_index = 0;
        u32  index_count = 0;
        i32  vertex_offset = 0;
        u32  material = 0;
        f32  view_depth = 0.0f;
        u8   blend = 0;       // BlendMode
        bool valid = false;
        bool double_sided = false;
        bool terrain = false;   // ADR-0024: terrain forward pipeline
        bool skinned = false;   // skinned pipeline (palette valid)
        bool skin_arena = false; // vertices live in the skinned arena
        bool visible = false;   // main view
        bool caster = false;
        u32  meshlet_count = 0; // ADR-0010: static meshes with meshlets
        u64  meshlets = 0;
        u64  meshlet_words = 0;
        const LodTable* lod_table = nullptr; // null = no chain (or LOD disabled)
        u64  lods = 0;   // the table's device address
        f32  lod_scale = 0.0f;
        u32  lod = 0;    // main-view level (CPU draws; mirrors gpu_cull.comp)
        u8   cascade_mask = 0;
        bool never_cull = false;
        u64  caster_hash = 0; // everything a shadow map sees of this instance
        u64  hash = 0;        // ... plus what a lit capture sees (material, palette range)
        AABB bounds{};
    };
    struct DrawItem {
        u64  key = 0;
        u32  instance = 0;
        u32  first_index = 0;
        u32  index_count = 0;
        i32  vertex_offset = 0;
        u32  pipeline = 0;
        bool skin_arena = false;
        bool skinned = false; // skinned pipeline permutation
        bool double_sided = false;
        u32  instance_count = 1; // ViewList batches: > 1 = instanced
        u32  full_index_count = 0; // LOD 0 count of the same submesh (statistics)
    };
    // Instanced draw list of one secondary view (cascade, shadow view, capture face): `instances`
    // holds instance indices, each batch covers [instance, instance + instance_count) of it.
    struct ViewList {
        std::vector<u32>      instances;
        std::vector<DrawItem> batches;
        u32                   base = 0; // offset of `instances` in the frame's uploaded list
        std::array<std::vector<u32>, kMaxMeshLods> buckets; // scratch of fill_view

        void clear() {
            instances.clear();
            batches.clear();
        }
    };
    // One pending cull of a secondary view (all of them run in parallel).
    struct ViewJob {
        ViewList*               out = nullptr;
        const std::vector<u32>* source = nullptr; // instance indices in batch order
        const Frustum*          frustum = nullptr; // null = cascade (ResolvedInstance::cascade_mask)
        MeshPass                pass = MeshPass::Shadow;
        u8                      cascade_bit = 0;
        LodView                 lod{};
    };
    // Sort key that makes instances of one instanced draw adjacent.
    struct BatchKey {
        u64 arena_mesh = 0; // skinned, arena, first_index
        u64 range = 0;      // vertex_offset, index_count
        u64 order = 0;      // masked, double-sided, instance
        auto operator<=>(const BatchKey&) const = default;
    };
    // What a shadow map layer (spot) / six layers (point) currently hold.
    struct ShadowCache {
        bool valid = false;
        u64  signature = 0;
    };
    // ADR-0012: one shadow view of a local light this frame (a spot, or one cube face of a point
    // light - ADR-0015). Index = GpuSpotShadow entry = view_index - 1 - kMaxCascades.
    struct SpotShadowSetup {
        u32     light = 0;        // index into gpu_lights_
        Mat4    view_proj{ 1.0f };
        Frustum frustum{};
        f32     texel_scale = 0.0f;
        u32     layer = 0;        // layer of spot_shadow_map_ or point_shadow_map_
        LodView lod{};            // chosen from the light (cached maps ignore the camera)
        bool    point = false;    // lives in point_shadow_map_
        bool    render = true;    // false = the layer still holds this view (shadow cache)
    };
    struct PointCandidate {
        u32  light = 0;
        Vec3 position{ 0.0f };
        f32  range = 1.0f;
    };
    struct SpotCandidate {
        u32  light = 0;
        Vec3 position{ 0.0f };
        Vec3 direction{ 0.0f, -1.0f, 0.0f };
        f32  range = 1.0f;
        f32  outer_cos = 0.8f;
    };
    struct CascadeSetup {
        u32                                  count = 0;
        std::array<CascadeMatrices, kMaxCascades> matrices{};
        std::array<f32, kMaxCascades>        splits{};
        std::array<Frustum, kMaxCascades>    frusta{};
    };

    // GPU-driven opaque path state for the frame being recorded (ADR-0009).
    struct GpuDrivenFrame {
        bool active = false;    // opaque + masked instances are culled on the GPU
        bool occlusion = false; // two-phase Hi-Z occlusion culling
        bool meshlets = false;  // ADR-0010: static candidates drawn with task + mesh shaders
        u32  candidates = 0;
        u32  cmd_capacity = 0;  // commands per phase region (power of two >= candidates)
        std::array<u32, kMaxDrawBatches> batch_count{};
        std::array<u32, kMaxDrawBatches> batch_offset{};
        u64          candidates_gpu = 0;
        u64          view_gpu = 0;
        GpuCullView* view_cpu = nullptr; // Hi-Z index patched while the graph records
    };
    // One CPU readback block per frame slot (counter statistics + pick id).
    struct ReadbackSlot {
        bool pending = false;
        bool gpu_stats = false;
        bool pick = false;
    };

    // renderer_impl.cpp
    void create_samplers();
    void destroy_samplers();
    [[nodiscard]] GpuMaterial make_gpu_material(const MaterialDesc& d) const;
    void rebuild_material_table();
    void defer_release(std::function<void()> fn);
    void process_releases(bool force_all);
    void ensure_brdf_lut();
    void destroy_persistent(PersistentTexture& t);

    // renderer_frame.cpp
    void setup_view(const RenderScene& scene);
    void setup_lights(const RenderScene& scene);
    void resolve_instances(const RenderScene& scene, GpuInstance* gpu_instances, u32* user_ids);
    void setup_cascades();
    void cull_cascades(const RenderScene& scene);
    void build_draw_lists(const RenderScene& scene);
    void write_frame_constants(const RenderScene& scene, GpuFrame& f, u64 instances, u64 materials,
                               u64 lights, u64 joints, u64 lines);
    void ensure_shadow_map();
    void setup_spot_shadows(); // spot (ADR-0012) + point (ADR-0015) shadow views
    void setup_spot_views();
    void setup_point_views();
    void cull_spot_shadows(const RenderScene& scene);
    void ensure_spot_shadow_map();
    void ensure_point_shadow_map();
    // ADR-0016: GI probe volume.
    void setup_gi(const RenderScene& scene);
    void cull_gi(const RenderScene& scene);
    struct GiVolumeState;
    bool ensure_gi_buffer(GiVolumeState& v, u32 probes);
    bool ensure_gi_capture();
    bool ensure_ssr_history(UVec2 half);
    // ADR-0017: reflection capture probes.
    struct ReflSlot;
    void setup_reflections(const RenderScene& scene);
    void cull_reflections(const RenderScene& scene);
    bool ensure_refl_slot(ReflSlot& slot, u32 size);
    void release_refl_slot(ReflSlot& slot, bool deferred);
    bool ensure_refl_capture(u32 size);
    void ensure_history();
    // ADR-0024 (post_process.cpp).
    void write_fog(const RenderScene& scene, GpuFrame& f) const;
    // Depth of field on the resolved HDR image; returns the input when off.
    [[nodiscard]] RGTexture add_depth_of_field(RenderGraph& g, const RenderScene& scene, RGTexture color, RGTexture depth,
                                               UVec2 size);
    // Histogram + adaptation of `color`; returns the state buffer (invalid when off).
    [[nodiscard]] RGBuffer add_auto_exposure(RenderGraph& g, const RenderScene& scene, RGTexture color, UVec2 size);
    // With `instances` set the items are ViewList batches: instanced through the uploaded list, or
    // (upload failed) one draw per listed instance.
    void draw_items(rhi::CommandList& cmd, std::span<const DrawItem> items, MeshPush push,
                    bool count_stats, const std::vector<u32>* instances = nullptr, u32 base = 0);
    void draw_view(rhi::CommandList& cmd, const ViewList& view, const MeshPush& push) {
        draw_items(cmd, view.batches, push, false, &view.instances, view.base);
    }
    // Instanced secondary views.
    void build_batch_order();
    [[nodiscard]] u32 view_lod(const ResolvedInstance& r, const LodView& view) const;
    [[nodiscard]] LodView main_lod_view() const;
    [[nodiscard]] f32 lod_threshold(f32 scale) const; // pixels
    void fill_view(const ViewJob& job) const;
    void cull_views(u32 slot); // runs view_jobs_ and uploads the instance lists
    void hash_frame_content(const RenderScene& scene);
    void invalidate_cached_work();
    void build_graph(const RenderScene& scene, const RenderTarget& target);
    // ADR-0009: GPU-driven culling, Hi-Z, picking readback.
    [[nodiscard]] bool gpu_culling_supported() const;
    [[nodiscard]] bool mesh_shading_supported() const;
    // `indices` = LOD 0 indices followed by the LOD list; `ranges` = submeshes, then every LOD.
    void build_mesh_meshlets(MeshRecord& rec, const MeshUpload& up, Span<const u32> indices,
                             Span<const Submesh> ranges);
    void write_cull_data(GpuCullInstance* candidates, GpuCullView* view);
    void collect_readbacks(u32 slot);
    void ensure_visibility_buffer(u32 instances);
    void ensure_readback_buffer();
    void draw_gpu_batches(rhi::CommandList& cmd, MeshPass pass, rhi::BufferHandle draws,
                          rhi::BufferHandle counters, MeshPush push, bool phase1, bool phase2);

    [[nodiscard]] bool shadows_active() const;
    [[nodiscard]] bool debug_view_active() const { return settings_.debug_view != DebugView::None; }

    rhi::Device&     device_;
    UVec2            output_size_;
    u32              frames_in_flight_ = 2;
    u64              frame_counter_ = 0;
    RendererSettings settings_{};
    RendererStats    stats_{};

    // samplers
    rhi::SamplerHandle material_sampler_;
    rhi::SamplerHandle linear_clamp_;
    rhi::SamplerHandle point_clamp_;
    rhi::SamplerHandle shadow_sampler_;

    std::unique_ptr<PipelineLibrary> pipelines_;
    GeometryArena                    geometry_;
    std::unique_ptr<ParticleSystem>  particles_;
    std::vector<u32>                 particle_textures_; // sampled index per scene emitter
    FrameArena                       frame_arena_;
    FrameArena                       list_arena_; // instance lists (sized after culling)
    std::unique_ptr<RGResourcePool>  rg_pool_;
    std::unique_ptr<RenderGraph>     graph_;

    HandlePool<MeshTag, MeshRecord>         meshes_;
    HandlePool<TextureTag, TextureRecord>   textures_;
    HandlePool<MaterialTag, MaterialRecord> materials_;
    HandlePool<EnvTag, EnvRecord>           environments_;
    std::vector<GpuMaterial>                material_table_; // [0] = default material
    std::vector<GpuTerrain>                 terrain_table_;  // ADR-0024, GpuMaterial::terrain
    bool                                    materials_dirty_ = true;
    std::vector<PendingRelease>             releases_;

    IblTexture                       brdf_lut_{};
    PersistentTexture                shadow_map_{};
    PersistentTexture                spot_shadow_map_{};  // ADR-0012: D32F array, point-clamp sampled
    PersistentTexture                point_shadow_map_{}; // ADR-0015: D32F array, 6 layers per point light
    // ADR-0016: GI probe volumes. A volume's probe buffer persists across frames (each frame
    // re-captures a few probes round-robin); it is cleared whenever its box or grid changes. States
    // are matched to the scene's volumes by box and grid.
    struct GiVolumeState {
        rhi::BufferHandle  buffer;
        u32                capacity = 0; // probes
        rhi::ResourceState state = rhi::ResourceState::Undefined;
        bool               clear = false;
        bool               visibility = true;
        bool               active = false; // this frame
        Vec3               min{ 0.0f };
        Vec3               max{ 0.0f };
        UVec3              counts{ 0 };
        f32                intensity = 1.0f;
        u32                probes = 0;
        u32                cursor = 0;     // next probe to capture
        u64                content = 0;    // frame content hash of the last capture
        u32                stable_captures = 0; // probes captured since the content changed
        u32                slot_base = 0;  // this frame's capture slots
        u32                slot_count = 0;
    };
    struct GiState {
        std::array<GiVolumeState, kMaxGiVolumes> volumes;
        std::array<u32, kMaxGiVolumes> order{}; // active volumes, smallest box first
        u32                count = 0;      // active this frame
        u32                rotation = 0;   // who gets the odd captures of the shared budget
        bool               too_many_logged = false;
        std::vector<u32>   slots;          // probe index per capture slot this frame
        u64                slots_gpu = 0;  // their frame-arena copy
        u64                volumes_gpu = 0;
        std::vector<SpotShadowSetup> views; // 6 per slot
    };
    GiState                          gi_{};
    // Screen-space reflections: the previous frame's scene colour at half resolution.
    PersistentTexture                ssr_history_{};
    bool                             ssr_history_valid_ = false;
    bool                             ssr_on_ = false; // this frame
    // ADR-0017: reflection probe slots (persistent across frames, keyed by ReflectionProbe::id). At
    // most one probe is captured per frame (refl_update_), into refl_capture_* then resolved into
    // the slot's environment cube, mip-mapped and GGX-prefiltered.
    struct ReflSlot {
        u32                                id = 0; // 0 = free
        Vec3                               position{ 0.0f };
        Vec3                               box_min{ 0.0f };
        Vec3                               box_max{ 0.0f };
        f32                                intensity = 1.0f;
        f32                                blend = 1.0f;
        u32                                size = 0;
        u32                                env_mips = 0;
        u32                                pre_mips = 0;
        rhi::TextureHandle                 env;
        rhi::TextureHandle                 pre;
        rhi::DescriptorHandle              env_sampled;
        rhi::DescriptorHandle              pre_sampled;
        std::vector<rhi::DescriptorHandle> env_views;
        std::vector<rhi::DescriptorHandle> pre_views;
        bool                               captured = false; // usable for shading (capture scheduled)
        bool                               written = false;  // cubes hold data (ShaderRead between frames)
        bool                               dirty = true;
        bool                               seen = false;
    };
    std::array<ReflSlot, kMaxReflectionProbes> refl_{};
    i32                              refl_update_ = -1; // slot captured this frame
    u32                              refl_cursor_ = 0;  // realtime round-robin
    u64                              refl_content_ = 0; // frame content hash of the last capture
    u32                              refl_stable_ = 0;  // captures since the content changed
    u32                              refl_idle_frames_ = 0;
    std::vector<SpotShadowSetup>     refl_views_;       // 6 capture faces of refl_update_
    std::vector<u32>                 refl_order_;       // captured slots, smallest box first
    PersistentTexture                refl_capture_color_{};
    PersistentTexture                refl_capture_depth_{};
    PersistentTexture                gi_capture_color_{}; // RGBA16F array, 6 layers per slot
    PersistentTexture                gi_capture_depth_{}; // D32F array, same layout
    std::array<PersistentTexture, 2> history_{};
    u32                              history_index_ = 0;
    bool                             history_valid_ = false;
    // ADR-0024: auto exposure state (scale, EV, histogram bins), persistent.
    rhi::BufferHandle                exposure_buffer_;
    rhi::ResourceState               exposure_state_ = rhi::ResourceState::Undefined;
    bool                             exposure_valid_ = false; // holds an adapted value
    Vec3                             exposure_camera_pos_{ 0.0f };
    Vec3                             exposure_camera_dir_{ 0.0f };
    Mat4                             prev_view_proj_{ 1.0f };
    bool                             has_prev_view_ = false;

    // per-frame scratch (capacity reused)
    ViewSetup                     view_{};
    CascadeSetup                  cascades_{};
    std::vector<GpuLight>         gpu_lights_;
    u32                           directional_count_ = 0;
    i32                           shadow_light_ = -1;
    Vec3                          shadow_dir_{ 0.0f, -1.0f, 0.0f };
    std::vector<ResolvedInstance> resolved_;
    std::vector<AABB>             chunk_caster_bounds_;
    AABB                          caster_bounds_{};
    bool                          has_casters_ = false;
    std::vector<DrawItem>         prepass_draws_;
    std::vector<DrawItem>         opaque_draws_;
    std::vector<DrawItem>         translucent_draws_;
    std::array<ViewList, kMaxCascades> cascade_draws_;
    std::vector<SpotCandidate>                       spot_candidates_;
    std::vector<SpotShadowSetup>                     spot_shadows_;
    std::vector<PointCandidate>                      point_candidates_;
    std::array<ViewList, kMaxLocalShadowViews> spot_draws_;
    std::array<ViewList, kMaxGiProbesPerFrame * kPointShadowFaces> gi_draws_;
    std::array<ViewList, kPointShadowFaces> refl_draws_;
    std::vector<ViewJob>          view_jobs_;
    std::vector<BatchKey>         batch_keys_;      // this frame's, unsorted
    std::vector<BatchKey>         last_batch_keys_; // batch_order_ is re-sorted only when they change
    std::vector<BatchKey>         sorted_keys_;
    std::vector<u32>              batch_order_;     // valid non-translucent instances
    std::array<std::vector<u32>, kMaxSpotShadows + kMaxPointShadows> light_casters_; // within range
    std::array<ShadowCache, kMaxSpotShadows>  spot_cache_{};
    std::array<ShadowCache, kMaxPointShadows> point_cache_{};
    u64                           instance_list_gpu_ = 0; // 0 = no list: draw per instance
    u64                           material_hash_ = 0;
    u64                           resource_epoch_ = 0;  // bumped by mesh/texture/environment changes
    u64                           content_hash_ = 0;    // lights + environment + instances + settings
    u64                           frame_gpu_address_ = 0;
    u32                           line_vertex_count_ = 0;
    u32                           frame_slot_ = 0;
    u32                           cpu_visible_ = 0; // instances drawn from CPU lists

    // ---- GPU-driven path + picking (ADR-0009) ----
    GpuDrivenFrame                 gpu_{};
    std::vector<GpuCullInstance>   cull_candidates_;
    rhi::BufferHandle              visibility_buffer_;  // u32 per frame instance, persistent
    u32                            visibility_capacity_ = 0;
    rhi::ResourceState             visibility_state_ = rhi::ResourceState::Undefined;
    bool                           visibility_clear_ = true;
    rhi::BufferHandle              readback_buffer_;    // GpuToCpu, kReadbackWords per slot
    rhi::ResourceState             readback_state_ = rhi::ResourceState::Undefined;
    std::vector<ReadbackSlot>      readback_slots_;
    std::array<u32, 6>             gpu_stats_latched_{}; // frustum, occlusion, visible, triangles, -, full
    std::vector<u8>                lod_history_;         // per frame instance: main-view level + 1
    u64                            no_lods_gpu_ = 0;     // this frame's chain-less LodTable
    bool                           lods_present_ = false; // some instance has a chain
    std::optional<UVec2>           pending_pick_;        // RenderTarget pixel of the next render()
    i32                            logged_cull_mode_ = -1;
    bool                           pick_this_frame_ = false;
    UVec2                          pick_pixel_{ 0 };     // internal-resolution pixel
    std::optional<u32>             pick_result_;
};

} // namespace aether::renderer
