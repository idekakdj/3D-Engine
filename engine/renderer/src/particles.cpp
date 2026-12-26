// particles.cpp — see particles.h.
#include "particles.h"

#include "aether/core/log.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace aether::renderer {

namespace {
constexpr f32 kMaxStep = 0.1f;           // a hitch never teleports particles
constexpr u32 kArgsStride = 32;          // VkDrawIndexedIndirectCommand (20 bytes), draw count (always 1), padding
constexpr u32 kArgsCountOffset = 20;
constexpr u16 kQuadIndices[6] = { 0, 1, 2, 2, 1, 3 };

rhi::Viewport viewport_of(UVec2 s) {
    return rhi::Viewport{ 0.0f, 0.0f, static_cast<f32>(s.x), static_cast<f32>(s.y), 0.0f, 1.0f };
}

f32 finite_or(f32 v, f32 fallback) { return std::isfinite(v) ? v : fallback; }
Vec2 range(Vec2 v) {
    const f32 lo = std::max(finite_or(v.x, 0.0f), 0.0f);
    return Vec2(lo, std::max(finite_or(v.y, lo), lo));
}
} // namespace

ParticleStep step_particle_clock(ParticleClock& c, const RenderParticleEmitter& e, f32 dt, u32 requested) {
    ParticleStep out;
    if (c.capacity == 0) {
        return out;
    }
    const bool starting = !c.started || e.restart != c.restart || (e.playing && !c.playing);
    c.started = true;
    c.restart = e.restart;
    c.playing = e.playing;
    if (starting) {
        c.elapsed = 0.0f;
        c.accumulator = 0.0;
    }
    const f32 before = c.elapsed;
    c.elapsed += dt;
    u64 bursts = requested;
    if (e.playing) {
        f32        emit = dt;
        const bool finite = e.duration > 0.0f;
        if (starting) {
            bursts += e.burst;
        }
        if (finite && e.loop) {
            if (std::floor(c.elapsed / e.duration) > std::floor(before / e.duration)) {
                bursts += e.burst;
            }
        } else if (finite) {
            emit = std::clamp(e.duration - before, 0.0f, dt);
        }
        c.accumulator += static_cast<f64>(std::max(finite_or(e.rate, 0.0f), 0.0f)) * static_cast<f64>(emit);
    }
    const f64 whole = std::floor(c.accumulator);
    c.accumulator -= whole;
    const u32 burst = static_cast<u32>(std::min<u64>(bursts, c.capacity));
    const u32 rate = static_cast<u32>(std::min(whole, static_cast<f64>(c.capacity - burst)));
    const u32 spawn = burst + rate;

    c.idle += dt;
    if (spawn == 0 && c.idle > c.longest_life) {
        // Everything has died: start over, so an idle emitter costs nothing.
        c.cursor = 0;
        c.used = 0;
        c.longest_life = 0.0f;
    }
    if (spawn > 0) {
        c.idle = 0.0f;
        c.longest_life = std::max(c.longest_life, range(e.lifetime).y + 0.05f);
        out.spawn_first = c.cursor;
        out.spawn_count = spawn;
        out.burst_count = burst;
        out.serial_base = c.serial;
        c.serial += spawn;
        c.used = std::min(c.capacity, c.used + spawn);
        c.cursor = (c.cursor + spawn) % c.capacity;
    }
    out.count = c.used;
    return out;
}

void ParticleSystem::release(State& s) {
    if (s.buffer.is_valid()) {
        device_.destroy(s.buffer); // deferred past in-flight frames by the device
        s.buffer = {};
    }
}

void ParticleSystem::clear() {
    for (auto& [id, s] : states_) {
        release(s);
    }
    states_.clear();
    bursts_seen_.clear();
    draws_.clear();
    if (quad_indices_.is_valid()) {
        device_.destroy(quad_indices_);
        quad_indices_ = {};
    }
    has_time_ = false;
}

u32 ParticleSystem::simulated_slots() const noexcept {
    u32 n = 0;
    for (const Draw& d : draws_) {
        n += d.push.count;
    }
    return n;
}

u64 ParticleSystem::upload_bytes(const RenderScene& scene) noexcept {
    return static_cast<u64>(std::min<usize>(scene.particle_emitters.size(), kMaxParticleEmitters)) *
           sizeof(GpuParticleEmitter);
}

bool ParticleSystem::ensure_index_buffer() {
    if (!quad_indices_.is_valid()) {
        rhi::BufferDesc d;
        d.size = sizeof(kQuadIndices);
        d.usage = rhi::BufferUsage::Index;
        d.memory = rhi::MemoryUsage::CpuToGpu;
        d.debug_name = "Particles.QuadIndices";
        quad_indices_ = device_.create_buffer(d);
        if (quad_indices_.is_valid()) {
            if (void* p = device_.map(quad_indices_)) {
                std::memcpy(p, kQuadIndices, sizeof(kQuadIndices));
            } else {
                device_.destroy(quad_indices_);
                quad_indices_ = {};
            }
        }
    }
    return quad_indices_.is_valid();
}

void ParticleSystem::prepare(const RenderScene& scene, void* upload, u64 gpu, std::span<const u32> texture_index) {
    draws_.clear();
    const f64 now = scene.particle_time;
    if (has_time_ && now < last_time_) {
        clear(); // the clock went back: another scene
    }
    const f32 dt = has_time_ ? std::min(static_cast<f32>(now - last_time_), kMaxStep) : 0.0f;
    last_time_ = now;
    has_time_ = true;

    const usize n = std::min<usize>(scene.particle_emitters.size(), kMaxParticleEmitters);
    // Emitters that left the scene give their buffers (and share of the budget) back first.
    for (auto& [id, s] : states_) {
        s.seen = false;
    }
    for (usize i = 0; i < n; ++i) {
        const RenderParticleEmitter& e = scene.particle_emitters[i];
        const auto it = states_.find(e.id);
        if (it != states_.end() && e.max_particles > 0) {
            it->second.seen = true;
        }
    }
    u32 total = 0;
    for (auto it = states_.begin(); it != states_.end();) {
        if (!it->second.seen) {
            release(it->second);
            it = states_.erase(it);
        } else {
            total += it->second.clock.capacity;
            it->second.seen = false; // now: handled this frame
            ++it;
        }
    }
    auto*       out = static_cast<GpuParticleEmitter*>(upload);
    for (usize i = 0; i < n; ++i) {
        const RenderParticleEmitter& e = scene.particle_emitters[i];
        if (e.id == 0 || e.max_particles == 0) {
            continue;
        }
        State& s = states_[e.id];
        if (s.seen) {
            continue; // duplicate id
        }
        s.seen = true;
        const u32 wanted = std::min(e.max_particles, kMaxParticlesPerEmitter);
        if (!s.buffer.is_valid() || s.requested != wanted) {
            total -= s.clock.capacity;
            release(s);
            s.clock = ParticleClock{};
            s.requested = wanted;
            const u32 capacity = std::min(wanted, kMaxParticlesTotal - std::min(total, kMaxParticlesTotal));
            if (capacity < wanted && !budget_warned_) {
                budget_warned_ = true;
                AE_LOG_WARN("Renderer", "particle budget of {} reached: emitters are capped", kMaxParticlesTotal);
            }
            if (capacity > 0) {
                rhi::BufferDesc d;
                d.size = static_cast<u64>(capacity) * sizeof(GpuParticle);
                d.usage = rhi::BufferUsage::Storage;
                d.debug_name = "Particles.State";
                s.buffer = device_.create_buffer(d);
                if (s.buffer.is_valid()) {
                    s.address = device_.buffer_device_address(s.buffer);
                    s.clock.capacity = capacity;
                    s.state = rhi::ResourceState::Undefined;
                    total += capacity;
                }
            }
        }
        u32& seen = bursts_seen_[e.id];
        const u32 requested = e.burst_total >= seen ? e.burst_total - seen : e.burst_total;
        seen = e.burst_total;
        if (!s.buffer.is_valid()) {
            continue;
        }
        const ParticleStep step = step_particle_clock(s.clock, e, dt, requested);
        const Vec3         position(e.transform[3]);
        const Vec3         previous = s.placed ? s.position : position;
        s.position = position;
        s.placed = true;
        if (step.count == 0) {
            continue;
        }

        const u32          slot = static_cast<u32>(draws_.size());
        GpuParticleEmitter g;
        g.transform = e.transform;
        g.color_start = e.color_start;
        g.color_mid = e.color_mid;
        g.color_end = e.color_end;
        g.gravity = e.gravity;
        g.drag = std::max(e.drag, 0.0f);
        g.direction = e.direction;
        g.cone_cos = std::cos(std::clamp(e.cone_angle, 0.0f, 3.14159f));
        g.box_half = glm::abs(e.box_half);
        g.radius = std::max(e.radius, 0.0f);
        g.size = glm::max(e.size, Vec3(0.0f));
        g.stretch = std::max(e.stretch, 0.0f);
        g.speed = Vec2(e.speed.x, std::max(e.speed.y, e.speed.x));
        g.lifetime = range(e.lifetime);
        g.prev_position = previous;
        g.turbulence = std::max(e.turbulence, 0.0f);
        g.softness = std::max(e.softness, 0.0f);
        g.bounce = std::clamp(e.bounce, 0.0f, 1.0f);
        g.time = s.clock.elapsed;
        g.shape = static_cast<u32>(e.shape);
        g.sprite = static_cast<u32>(e.sprite);
        g.flags = (e.local_space ? kParticleFlagLocal : 0u) | (e.lit ? kParticleFlagLit : 0u) |
                  (e.collision ? kParticleFlagCollide : 0u);
        g.texture = i < texture_index.size() ? texture_index[i] : kGpuInvalidIndex;
        g.seed = e.seed;
        std::memcpy(&out[slot], &g, sizeof(g));

        Draw d;
        d.buffer = s.buffer;
        d.state = &s.state;
        d.alpha = e.blend == ParticleBlend::Alpha;
        d.push.emitter = gpu + static_cast<u64>(slot) * sizeof(GpuParticleEmitter);
        d.push.particles = s.address;
        d.push.count = step.count;
        d.push.capacity = s.clock.capacity;
        d.push.spawn_first = step.spawn_first;
        d.push.spawn_count = step.spawn_count;
        d.push.burst_count = step.burst_count;
        d.push.serial_base = step.serial_base;
        d.push.dt = dt;
        draws_.push_back(d);
    }
}

void ParticleSystem::add_simulate_passes(RenderGraph& g, PipelineLibrary& pipelines, u64 frame, RGTexture depth) {
    alive_ = {};
    args_ = {};
    if (draws_.empty() || !ensure_index_buffer()) {
        draws_.clear();
        return;
    }
    u64 slots = 0;
    for (const Draw& d : draws_) {
        slots += d.push.count;
    }
    RGBufferDesc ld;
    ld.size = slots * sizeof(u32);
    alive_ = g.create_buffer(ld, "Particles.Alive");
    RGBufferDesc ad;
    ad.size = static_cast<u64>(draws_.size()) * kArgsStride;
    args_ = g.create_buffer(ad, "Particles.DrawArgs");

    g.add_pass("Particles.Reset")
        .write(args_, rhi::ResourceState::TransferDst)
        .execute([this](RGContext& ctx) {
            for (u64 i = 0; i < draws_.size(); ++i) {
                ctx.cmd.fill_buffer(ctx.buffer(args_), i * kArgsStride, 4, 6u);       // index count
                ctx.cmd.fill_buffer(ctx.buffer(args_), i * kArgsStride + 4, 16, 0u); // the rest
                ctx.cmd.fill_buffer(ctx.buffer(args_), i * kArgsStride + kArgsCountOffset, 4, 1u);
            }
        });
    g.add_pass("Particles.Sim")
        .read(depth, rhi::ResourceState::ShaderRead)
        .write(args_, rhi::ResourceState::ShaderWrite)
        .write(alive_, rhi::ResourceState::ShaderWrite)
        .side_effect() // the particle buffers persist
        .execute([this, &pipelines, frame, depth](RGContext& ctx) {
            ctx.cmd.bind_pipeline(pipelines.get(PipelineId::ParticleSim));
            for (Draw& d : draws_) {
                ctx.cmd.barrier(d.buffer, *d.state, rhi::ResourceState::ShaderWrite);
            }
            u64 list = ctx.address(alive_);
            u64 args = ctx.address(args_);
            for (Draw& d : draws_) {
                d.push.frame = frame;
                d.push.alive = list;
                d.push.args = args;
                d.push.depth_tex = ctx.sampled(depth);
                ctx.cmd.push_constants(rhi::ShaderStage::Compute, 0, sizeof(d.push), &d.push);
                ctx.cmd.dispatch((d.push.count + kParticleGroupSize - 1) / kParticleGroupSize, 1, 1);
                list += static_cast<u64>(d.push.count) * sizeof(u32);
                args += kArgsStride;
            }
            for (Draw& d : draws_) {
                ctx.cmd.barrier(d.buffer, rhi::ResourceState::ShaderWrite, rhi::ResourceState::ShaderRead);
                *d.state = rhi::ResourceState::ShaderRead;
            }
        });
}

RGTexture ParticleSystem::add_draw_passes(RenderGraph& g, PipelineLibrary& pipelines, u64 frame, RGTexture depth,
                                          RGTexture scene_color, UVec2 size, u32& draw_calls) {
    if (draws_.empty() || !args_.valid()) {
        return scene_color;
    }
    const bool any_alpha = std::any_of(draws_.begin(), draws_.end(), [](const Draw& d) { return d.alpha; });

    const auto draw = [this, frame, depth, size, &draw_calls](RGContext& ctx, rhi::PipelineHandle pipeline,
                                                             bool alpha) {
        ctx.cmd.bind_pipeline(pipeline);
        ctx.cmd.bind_index_buffer(quad_indices_, 0, true);
        u64 list = ctx.address(alive_);
        for (usize i = 0; i < draws_.size(); ++i) {
            const Draw& d = draws_[i];
            if (d.alpha == alpha) {
                ParticleDrawPush p;
                p.frame = frame;
                p.emitter = d.push.emitter;
                p.particles = d.push.particles;
                p.alive = list;
                p.depth_tex = ctx.sampled(depth);
                ctx.cmd.push_constants(rhi::ShaderStage::AllGraphics, 0, sizeof(p), &p);
                const u64 at = static_cast<u64>(i) * kArgsStride;
                if (device_.features().draw_indirect_count) {
                    // An explicit count of 1: after any draw with a count buffer, Mesa's lavapipe
                    // (25.2) keeps applying that old count to draws without one.
                    ctx.cmd.draw_indexed_indirect_count(ctx.buffer(args_), at, ctx.buffer(args_), at + kArgsCountOffset,
                                                        1, kArgsStride);
                } else {
                    ctx.cmd.draw_indexed_indirect(ctx.buffer(args_), at, 1, kArgsStride);
                }
                ++draw_calls;
            }
            list += static_cast<u64>(d.push.count) * sizeof(u32);
        }
    };

    RGTextureDesc td;
    td.width = size.x;
    td.height = size.y;
    RGTexture accum;
    RGTexture weight;
    if (any_alpha) {
        td.format = kHdrFormat;
        accum = g.create_texture(td, "Particles.Accum");
        td.format = rhi::Format::R16F;
        weight = g.create_texture(td, "Particles.Weight");
        g.add_pass("Particles.Alpha")
            .write(accum, rhi::ResourceState::ColorAttachment)
            .write(weight, rhi::ResourceState::ColorAttachment)
            .read(depth, rhi::ResourceState::ShaderRead)
            .read(args_, rhi::ResourceState::IndirectArgument)
            .read(alive_, rhi::ResourceState::ShaderRead)
            .execute([draw, &pipelines, accum, weight, size](RGContext& ctx) {
                rhi::RenderingInfo ri;
                ri.render_area = size;
                ri.color.push_back(rhi::ColorAttachment{ ctx.texture(accum), 0, 0, rhi::LoadOp::Clear,
                                                         rhi::StoreOp::Store, Vec4(0.0f, 0.0f, 0.0f, 1.0f) });
                ri.color.push_back(rhi::ColorAttachment{ ctx.texture(weight), 0, 0, rhi::LoadOp::Clear,
                                                         rhi::StoreOp::Store, Vec4(0.0f) });
                ctx.cmd.begin_rendering(ri);
                ctx.cmd.set_viewport(viewport_of(size));
                ctx.cmd.set_scissor(rhi::Scissor{ 0, 0, size.x, size.y });
                draw(ctx, pipelines.get(PipelineId::ParticleAlpha), true);
                ctx.cmd.end_rendering();
            });
    }
    td.format = kHdrFormat;
    const RGTexture result = g.create_texture(td, "SceneColor.Particles");
    RGPassBuilder   pass = g.add_pass("Particles.Composite");
    pass.write(result, rhi::ResourceState::ColorAttachment)
        .read(scene_color, rhi::ResourceState::ShaderRead)
        .read(depth, rhi::ResourceState::ShaderRead)
        .read(args_, rhi::ResourceState::IndirectArgument)
        .read(alive_, rhi::ResourceState::ShaderRead);
    if (any_alpha) {
        pass.read(accum, rhi::ResourceState::ShaderRead).read(weight, rhi::ResourceState::ShaderRead);
    }
    pass.execute([draw, &pipelines, &draw_calls, result, scene_color, accum, weight, size, any_alpha](RGContext& ctx) {
        rhi::RenderingInfo ri;
        ri.render_area = size;
        ri.color.push_back(rhi::ColorAttachment{ ctx.texture(result), 0, 0, rhi::LoadOp::DontCare,
                                                 rhi::StoreOp::Store, Vec4(0.0f) });
        ctx.cmd.begin_rendering(ri);
        ctx.cmd.set_viewport(viewport_of(size));
        ctx.cmd.set_scissor(rhi::Scissor{ 0, 0, size.x, size.y });
        ctx.cmd.bind_pipeline(pipelines.get(PipelineId::ParticleComposite));
        ParticleCompositePush p;
        p.scene_tex = ctx.sampled(scene_color);
        if (any_alpha) {
            p.accum_tex = ctx.sampled(accum);
            p.weight_tex = ctx.sampled(weight);
        }
        ctx.cmd.push_constants(rhi::ShaderStage::AllGraphics, 0, sizeof(p), &p);
        ctx.cmd.draw(3);
        ++draw_calls;
        draw(ctx, pipelines.get(PipelineId::ParticleAdditive), false);
        ctx.cmd.end_rendering();
    });
    return result;
}

} // namespace aether::renderer
