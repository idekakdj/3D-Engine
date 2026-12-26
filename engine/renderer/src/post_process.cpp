// post_process.cpp — RendererImpl's post effects (ADR-0024): fog constants, depth of field and auto
// exposure. Colour grading lives in the tonemap pass (renderer_frame.cpp, post_math.cpp).
#include "renderer_impl.h"

#include "post_math.h"

#include "aether/core/log.h"

#include <algorithm>
#include <cmath>

namespace aether::renderer {

namespace {
constexpr u32 kDofTile = 8; // half-res pixels per tile of the near-field dilation

u32 group_count(u32 n) { return (n + 7u) / 8u; }
} // namespace

void RendererImpl::write_fog(const RenderScene& scene, GpuFrame& f) const {
    const PostProcessSettings& s = scene.post;
    if (!s.fog || debug_view_active()) {
        return; // fog_on stays 0
    }
    f.fog_on = 1;
    f.fog_color = glm::max(s.fog_color, Vec3(0.0f));
    f.fog_density = std::max(s.fog_density, 0.0f);
    f.fog_height = s.fog_height;
    f.fog_height_falloff = std::max(s.fog_height_falloff, 0.0f);
    f.fog_start = std::max(s.fog_start, 0.0f);
    f.fog_max_opacity = std::clamp(s.fog_max_opacity, 0.0f, 1.0f);
    f.fog_sun_exponent = std::max(s.fog_sun_exponent, 1.0f);
    f.fog_sun_color = f.fog_color;
    if (directional_count_ > 0) {
        f.fog_sun_dir = -gpu_lights_[0].direction;
        f.fog_sun_color = glm::mix(f.fog_color, glm::max(s.fog_sun_color, Vec3(0.0f)),
                                   std::clamp(s.fog_sun_intensity, 0.0f, 1.0f)) *
                          std::max(s.fog_sun_intensity, 1.0f);
    }
}

RGTexture RendererImpl::add_depth_of_field(RenderGraph& g, const RenderScene& scene, RGTexture color, RGTexture depth,
                                           UVec2 size) {
    const PostProcessSettings& s = scene.post;
    const bool ready = pipelines_->valid(PipelineId::DofPrepare) && pipelines_->valid(PipelineId::DofTiles) &&
                       pipelines_->valid(PipelineId::DofGather) && pipelines_->valid(PipelineId::DofComposite);
    if (!s.depth_of_field || !(s.aperture > 0.0f) || !(s.max_blur > 0.0f) || !ready) {
        return color;
    }
    const UVec2 half = glm::max((size + UVec2(1)) / 2u, UVec2(1));
    const UVec2 tiles = (half + UVec2(kDofTile - 1)) / kDofTile;
    DofPush base;
    base.frame = frame_gpu_address_;
    base.focus = std::max(s.focus_distance, 0.05f);
    base.max_px = std::min(s.max_blur * 0.01f * static_cast<f32>(half.y), 32.0f);
    base.aperture_px = std::min(s.aperture * 0.01f * static_cast<f32>(half.y), 64.0f);

    RGTextureDesc d;
    d.format = kHdrFormat;
    d.width = half.x;
    d.height = half.y;
    const RGTexture half_color = g.create_texture(d, "DoF.Half");
    const RGTexture far_blur = g.create_texture(d, "DoF.Far");
    const RGTexture near_blur = g.create_texture(d, "DoF.Near");
    d.width = tiles.x;
    d.height = tiles.y;
    const RGTexture tile_max = g.create_texture(d, "DoF.TileMax");
    const RGTexture tile_near = g.create_texture(d, "DoF.TileNear");
    d.width = size.x;
    d.height = size.y;
    const RGTexture out = g.create_texture(d, "SceneColor.DoF");

    g.add_pass("DoF.Prepare")
        .read(color, rhi::ResourceState::ShaderRead)
        .read(depth, rhi::ResourceState::ShaderRead)
        .write(half_color, rhi::ResourceState::ShaderWrite)
        .execute([this, base, color, depth, half_color, half](RGContext& ctx) {
            DofPush p = base;
            p.color_tex = ctx.sampled(color);
            p.depth_tex = ctx.sampled(depth);
            p.out_img = ctx.storage(half_color);
            p.size = half;
            ctx.cmd.bind_pipeline(pipelines_->get(PipelineId::DofPrepare));
            ctx.cmd.push_constants(rhi::ShaderStage::Compute, 0, sizeof(p), &p);
            ctx.cmd.dispatch(group_count(half.x), group_count(half.y), 1);
        });
    // Largest near blur per tile, then spread to the tiles it can reach.
    for (u32 mode = 0; mode < 2; ++mode) {
        const RGTexture src = mode == 0 ? half_color : tile_max;
        const RGTexture dst = mode == 0 ? tile_max : tile_near;
        g.add_pass(mode == 0 ? "DoF.TileMax" : "DoF.TileDilate")
            .read(src, rhi::ResourceState::ShaderRead)
            .write(dst, rhi::ResourceState::ShaderWrite)
            .execute([this, base, src, dst, tiles, mode](RGContext& ctx) {
                DofPush p = base;
                p.half_tex = ctx.sampled(src);
                p.out_img = ctx.storage(dst);
                p.size = tiles;
                p.mode = mode;
                ctx.cmd.bind_pipeline(pipelines_->get(PipelineId::DofTiles));
                ctx.cmd.push_constants(rhi::ShaderStage::Compute, 0, sizeof(p), &p);
                ctx.cmd.dispatch(group_count(tiles.x), group_count(tiles.y), 1);
            });
    }
    g.add_pass("DoF.Gather")
        .read(half_color, rhi::ResourceState::ShaderRead)
        .read(tile_near, rhi::ResourceState::ShaderRead)
        .write(far_blur, rhi::ResourceState::ShaderWrite)
        .write(near_blur, rhi::ResourceState::ShaderWrite)
        .execute([this, base, half_color, tile_near, far_blur, near_blur, half](RGContext& ctx) {
            DofPush p = base;
            p.half_tex = ctx.sampled(half_color);
            p.tile_tex = ctx.sampled(tile_near);
            p.out_img = ctx.storage(far_blur);
            p.out_img2 = ctx.storage(near_blur);
            p.size = half;
            ctx.cmd.bind_pipeline(pipelines_->get(PipelineId::DofGather));
            ctx.cmd.push_constants(rhi::ShaderStage::Compute, 0, sizeof(p), &p);
            ctx.cmd.dispatch(group_count(half.x), group_count(half.y), 1);
        });
    g.add_pass("DoF.Composite")
        .read(color, rhi::ResourceState::ShaderRead)
        .read(depth, rhi::ResourceState::ShaderRead)
        .read(far_blur, rhi::ResourceState::ShaderRead)
        .read(near_blur, rhi::ResourceState::ShaderRead)
        .write(out, rhi::ResourceState::ShaderWrite)
        .execute([this, base, color, depth, far_blur, near_blur, out, size](RGContext& ctx) {
            DofPush p = base;
            p.color_tex = ctx.sampled(color);
            p.depth_tex = ctx.sampled(depth);
            p.far_tex = ctx.sampled(far_blur);
            p.near_tex = ctx.sampled(near_blur);
            p.out_img = ctx.storage(out);
            p.size = size;
            ctx.cmd.bind_pipeline(pipelines_->get(PipelineId::DofComposite));
            ctx.cmd.push_constants(rhi::ShaderStage::Compute, 0, sizeof(p), &p);
            ctx.cmd.dispatch(group_count(size.x), group_count(size.y), 1);
        });
    return out;
}

RGBuffer RendererImpl::add_auto_exposure(RenderGraph& g, const RenderScene& scene, RGTexture color, UVec2 size) {
    const PostProcessSettings& s = scene.post;
    if (!s.auto_exposure || !pipelines_->valid(PipelineId::ExposureHistogram) ||
        !pipelines_->valid(PipelineId::ExposureAdapt)) {
        return {};
    }
    const u64 bytes = kExposureStateHeader + kExposureBins * sizeof(u32);
    if (!exposure_buffer_.is_valid()) {
        rhi::BufferDesc d;
        d.size = bytes;
        d.usage = rhi::BufferUsage::Storage | rhi::BufferUsage::TransferDst;
        d.debug_name = "Renderer.Exposure";
        exposure_buffer_ = device_.create_buffer(d);
        exposure_state_ = rhi::ResourceState::Undefined;
        exposure_valid_ = false;
        if (!exposure_buffer_.is_valid()) {
            AE_LOG_ERROR("Renderer", "auto exposure: buffer creation failed");
            return {};
        }
    }
    // A camera cut (jump or sharp turn) snaps instead of adapting.
    if (glm::distance(view_.camera_pos, exposure_camera_pos_) > 5.0f ||
        glm::dot(view_.forward, exposure_camera_dir_) < 0.7f) {
        exposure_valid_ = false;
    }
    exposure_camera_pos_ = view_.camera_pos;
    exposure_camera_dir_ = view_.forward;

    ExposurePush base;
    base.reset = exposure_valid_ ? 0u : 1u;
    base.size = glm::max(size / 2u, UVec2(1));
    base.low = std::clamp(s.low_percentile, 0.0f, 1.0f);
    base.high = std::clamp(s.high_percentile, base.low, 1.0f);
    base.min_ev = s.min_ev;
    base.max_ev = std::max(s.max_ev, s.min_ev);
    const f32 dt = std::clamp(s.delta_time, 0.0f, 0.25f);
    base.blend_up = adapt_blend(dt, s.speed_up);
    base.blend_down = adapt_blend(dt, s.speed_down);
    exposure_valid_ = true;

    const RGBuffer state = g.import_buffer(exposure_buffer_, bytes, exposure_state_, rhi::ResourceState::ShaderRead,
                                           "Exposure.State");
    exposure_state_ = rhi::ResourceState::ShaderRead;
    g.add_pass("Exposure.Clear")
        .write(state, rhi::ResourceState::TransferDst)
        .execute([state](RGContext& ctx) {
            ctx.cmd.fill_buffer(ctx.buffer(state), kExposureStateHeader, kExposureBins * sizeof(u32), 0u);
        });
    g.add_pass("Exposure.Histogram")
        .read(color, rhi::ResourceState::ShaderRead)
        .write(state, rhi::ResourceState::ShaderWrite)
        .execute([this, base, color, state](RGContext& ctx) {
            ExposurePush p = base;
            p.state = ctx.address(state);
            p.color_tex = ctx.sampled(color);
            ctx.cmd.bind_pipeline(pipelines_->get(PipelineId::ExposureHistogram));
            ctx.cmd.push_constants(rhi::ShaderStage::Compute, 0, sizeof(p), &p);
            ctx.cmd.dispatch(group_count(p.size.x), group_count(p.size.y), 1);
        });
    g.add_pass("Exposure.Adapt")
        .write(state, rhi::ResourceState::ShaderWrite)
        .execute([this, base, state](RGContext& ctx) {
            ExposurePush p = base;
            p.state = ctx.address(state);
            ctx.cmd.bind_pipeline(pipelines_->get(PipelineId::ExposureAdapt));
            ctx.cmd.push_constants(rhi::ShaderStage::Compute, 0, sizeof(p), &p);
            ctx.cmd.dispatch(1, 1, 1);
        });
    return state;
}

} // namespace aether::renderer
