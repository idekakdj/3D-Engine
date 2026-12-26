// particle_tests.cpp — the emitter clock (births, caps, cycles) and the particle passes on the
// validating mock device (lifecycle, budget, disappearing emitters, no cost without emitters).
#include "mock_device.h"
#include "particles.h"

#include "aether/renderer/renderer.h"

#include <doctest/doctest.h>

#include <algorithm>

using namespace aether;
using namespace aether::renderer;

namespace {
RenderParticleEmitter emitter(u32 id) {
    RenderParticleEmitter e;
    e.id = id;
    e.rate = 100.0f;
    e.max_particles = 1000;
    e.lifetime = Vec2(0.5f, 1.0f);
    return e;
}

u32 state_buffers(const test::MockState& s) {
    u32 n = 0;
    for (const auto& [id, d] : s.buffers) {
        n += d.debug_name == "Particles.State" ? 1u : 0u;
    }
    return n;
}
} // namespace

TEST_CASE("particle clock: rate, bursts, ring cursor and idle reset") {
    ParticleClock c;
    c.capacity = 100;
    RenderParticleEmitter e = emitter(1);
    e.rate = 25.0f;
    e.burst = 10;
    ParticleStep s = step_particle_clock(c, e, 0.0f, 0); // first step: the start burst only
    CHECK(s.spawn_count == 10);
    CHECK(s.burst_count == 10);
    CHECK(s.count == 10);
    // Fractions of a particle are carried over: 25/s at 10 ms steps = 1 particle every 4 steps.
    u32 born = 0;
    for (int i = 0; i < 100; ++i) {
        born += step_particle_clock(c, e, 0.01f, 0).spawn_count;
    }
    CHECK(born >= 24);
    CHECK(born <= 25);
    // Paused (dt 0): nothing is born, everything stays.
    s = step_particle_clock(c, e, 0.0f, 0);
    CHECK(s.spawn_count == 0);
    CHECK(s.count == 10 + born);
    // A request larger than the emitter is capped; the ring wraps and the range stays full.
    s = step_particle_clock(c, e, 0.0f, 1000);
    CHECK(s.spawn_count == 100);
    CHECK(s.count == 100);
    CHECK(c.cursor == s.spawn_first);
    // Stopped: the particles live out their life, then the emitter costs nothing.
    e.playing = false;
    CHECK(step_particle_clock(c, e, 0.1f, 0).count == 100);
    for (int i = 0; i < 12; ++i) {
        s = step_particle_clock(c, e, 0.1f, 0);
    }
    CHECK(s.count == 0);
    // Playing again starts a new cycle with its burst, from slot 0.
    e.playing = true;
    s = step_particle_clock(c, e, 0.0f, 0);
    CHECK(s.spawn_first == 0);
    CHECK(s.burst_count == 10);
}

TEST_CASE("particle clock: finite and looping durations") {
    RenderParticleEmitter e = emitter(1);
    e.rate = 100.0f;
    e.burst = 5;
    e.duration = 0.25f;
    e.loop = false;
    ParticleClock once;
    once.capacity = 1000;
    u32 born = 0;
    for (int i = 0; i < 20; ++i) {
        born += step_particle_clock(once, e, 0.05f, 0).spawn_count;
    }
    CHECK(born >= 5 + 24);
    CHECK(born <= 5 + 25);
    e.restart = 1;
    CHECK(step_particle_clock(once, e, 0.0f, 0).burst_count == 5);

    e.loop = true;
    e.rate = 0.0f;
    ParticleClock looping;
    looping.capacity = 1000;
    born = 0;
    for (int i = 0; i < 10; ++i) { // 1 s = 4 cycle starts after the first
        born += step_particle_clock(looping, e, 0.1f, 0).spawn_count;
    }
    CHECK(born == 5 * 5);
}

TEST_CASE("renderer: particle emitters on the mock device") {
    test::MockDevice device;
    auto             created = Renderer::create(RendererDesc{ &device, UVec2(64, 64) });
    REQUIRE(created);
    std::unique_ptr<Renderer> r = std::move(created.value());
    const rhi::TextureHandle  target = device.make_target(64, 64);
    RenderScene               scene;
    const auto render = [&] {
        r->render(scene, device.cmd_, RenderTarget{ target, rhi::Format::BGRA8Unorm, UVec2(64, 64) });
    };
    const auto frame_work = [&] {
        const u32 draws = device.state.draws, dispatches = device.state.dispatches;
        render();
        return UVec2(device.state.draws - draws, device.state.dispatches - dispatches);
    };
    render();
    const UVec2 empty = frame_work();
    CHECK(state_buffers(device.state) == 0);

    scene.particle_emitters = { emitter(1), emitter(2) };
    scene.particle_emitters[1].blend = ParticleBlend::Alpha;
    frame_work(); // first sight: nothing born yet
    CHECK(r->stats().particle_emitters == 0);
    scene.particle_time = 0.1;
    const UVec2 busy = frame_work();
    CHECK(r->stats().particle_emitters == 2);
    CHECK(r->stats().particle_slots == 20);
    CHECK(busy.x == empty.x + 3); // composite + two indirect draws
    CHECK(busy.y == empty.y + 2); // one simulation dispatch per emitter
    CHECK(state_buffers(device.state) == 2);

    // Paused: the same particles are simulated and drawn, none are born.
    frame_work();
    CHECK(r->stats().particle_slots == 20);

    // An emitter leaves the scene: its buffer goes.
    scene.particle_emitters.pop_back();
    scene.particle_time = 0.2;
    frame_work();
    CHECK(state_buffers(device.state) == 1);
    CHECK(r->stats().particle_emitters == 1);

    // The clock goes back (another scene): state starts over.
    scene.particle_time = 0.0;
    frame_work();
    CHECK(r->stats().particle_slots == 0);
    CHECK(state_buffers(device.state) == 1);

    // Far more than the budget: capped, not failing.
    scene.particle_emitters.clear();
    for (u32 i = 1; i <= 4; ++i) {
        RenderParticleEmitter e = emitter(10 + i);
        e.max_particles = 1'000'000;
        e.burst = 1'000'000;
        scene.particle_emitters.push_back(e);
    }
    frame_work();
    CHECK(r->stats().particle_slots == 200'000);
    CHECK(state_buffers(device.state) == 2);

    // Bursts requested by gameplay are honoured once.
    scene.particle_emitters = { emitter(50) };
    scene.particle_emitters[0].rate = 0.0f;
    scene.particle_emitters[0].burst_total = 7;
    frame_work();
    frame_work();
    CHECK(r->stats().particle_slots == 7);

    // No emitters again: no passes, no buffers.
    scene.particle_emitters.clear();
    CHECK(frame_work() == empty);
    CHECK(state_buffers(device.state) == 0);

    CHECK(device.cmd_.balanced());
    CHECK(device.state.errors.empty());
    for (const std::string& e : device.state.errors) {
        MESSAGE(e);
    }
    r.reset();
    CHECK(state_buffers(device.state) == 0);
}
