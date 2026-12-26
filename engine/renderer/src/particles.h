// particles.h — GPU-simulated particle emitters (RenderScene::particle_emitters).
//
// Private header. Each emitter owns a persistent particle buffer used as a ring: the CPU decides
// how many particles are born into which slots (deterministic for a given sequence of
// particle_time values), a compute shader spawns / integrates them and builds the list + indirect
// draw of the living ones. Passes, only when some emitter has live particles:
//   Particles.Reset -> Particles.Sim (after the depth prepass: screen-space collision)
//   -> Particles.Alpha (weighted blended OIT, only with alpha emitters)
//   -> Particles.Composite (scene colour + resolved alpha, then additive billboards)
// The composite runs after TAA (no ghost trails; particles use the unjittered camera), before
// bloom and tonemapping. Main thread only.
#pragma once

#include "gpu_data.h"
#include "pipelines.h"
#include "render_graph.h"

#include "aether/renderer/render_scene.h"
#include "aether/rhi/device.h"

#include <span>
#include <unordered_map>
#include <vector>

namespace aether::renderer {

// What one emitter does in one step (pure CPU bookkeeping, unit-tested).
struct ParticleClock {
    u32  capacity = 0;
    u32  cursor = 0;          // next slot to be born into
    u32  used = 0;            // slots [0, used) have been written (= the simulated range)
    u32  serial = 0;          // particles born so far
    f64  accumulator = 0.0;   // fractional particles of the rate
    f32  elapsed = 0.0f;      // seconds since the emission cycle started
    f32  idle = 0.0f;         // seconds since the last birth
    f32  longest_life = 0.0f; // of the particles born since the emitter was last empty
    u32  restart = 0;
    bool started = false;
    bool playing = false;
};

struct ParticleStep {
    u32 count = 0;       // slots to simulate (0 = nothing alive, no work)
    u32 spawn_first = 0;
    u32 spawn_count = 0;
    u32 burst_count = 0;
    u32 serial_base = 0;
};

// Advances `clock` by `dt` seconds; `requested` = extra particles asked for since the last step.
[[nodiscard]] ParticleStep step_particle_clock(ParticleClock& clock, const RenderParticleEmitter& e, f32 dt,
                                               u32 requested);

class ParticleSystem {
public:
    explicit ParticleSystem(rhi::Device& device) : device_(device) {}
    ~ParticleSystem() { clear(); }
    ParticleSystem(const ParticleSystem&) = delete;
    ParticleSystem& operator=(const ParticleSystem&) = delete;

    // Drops every emitter and its buffer (the device defers the destruction).
    void clear();

    // Bytes of frame-arena memory prepare() needs.
    [[nodiscard]] static u64 upload_bytes(const RenderScene& scene) noexcept;

    // CPU step, once per render: reconciles the emitters, plans births and fills `upload`
    // (upload_bytes() of mapped memory at GPU address `gpu`). `texture_index` holds the sampled
    // index per scene emitter (or kGpuInvalidIndex).
    void prepare(const RenderScene& scene, void* upload, u64 gpu, std::span<const u32> texture_index);
    // Forgets this frame's draws (nothing to simulate: the clock still advances next time).
    void skip() noexcept { draws_.clear(); }

    [[nodiscard]] bool active() const noexcept { return !draws_.empty(); }
    [[nodiscard]] u32  active_emitters() const noexcept { return static_cast<u32>(draws_.size()); }
    [[nodiscard]] u32  simulated_slots() const noexcept;
    [[nodiscard]] u32  emitter_states() const noexcept { return static_cast<u32>(states_.size()); }

    // Records Particles.Reset + Particles.Sim. Call after the depth prepass.
    void add_simulate_passes(RenderGraph& g, PipelineLibrary& pipelines, u64 frame, RGTexture depth);
    // Records the draw passes over `scene_color`; returns the image with the particles.
    [[nodiscard]] RGTexture add_draw_passes(RenderGraph& g, PipelineLibrary& pipelines, u64 frame, RGTexture depth,
                                            RGTexture scene_color, UVec2 size, u32& draw_calls);

private:
    struct State {
        rhi::BufferHandle  buffer;
        u64                address = 0;
        u32                requested = 0; // max_particles the buffer was made for
        rhi::ResourceState state = rhi::ResourceState::Undefined;
        ParticleClock      clock;
        Vec3               position{ 0.0f }; // of the last step
        bool               placed = false;
        bool               seen = false;
    };
    struct Draw {
        rhi::BufferHandle   buffer;
        rhi::ResourceState* state = nullptr; // into states_ (stable: unordered_map nodes)
        ParticleSimPush     push{};
        bool                alpha = false;
    };

    void release(State& s);
    [[nodiscard]] bool ensure_index_buffer();

    rhi::Device&                   device_;
    std::unordered_map<u32, State> states_;
    // burst_total already honoured per emitter id; outlives a hidden emitter's state.
    std::unordered_map<u32, u32> bursts_seen_;
    std::vector<Draw>            draws_;
    rhi::BufferHandle            quad_indices_;
    RGBuffer                     alive_{};
    RGBuffer                     args_{};
    f64                          last_time_ = 0.0;
    bool                         has_time_ = false;
    bool                         budget_warned_ = false;
};

} // namespace aether::renderer
