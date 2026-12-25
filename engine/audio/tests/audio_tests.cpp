// aether.audio tests — offline mixing (no sound device): clips are generated into a temp
// content folder and the engine's output is measured from render().
#include "aether/audio/audio_engine.h"
#include "aether/audio/audio_subsystem.h"
#include "aether/scene/transform_utils.h"
#include "aether/scene/world.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace aether;
using namespace aether::audio;

namespace {

constexpr u32 kRate = 48000;

void put_le(std::ofstream& f, std::uint32_t v, int bytes) {
    for (int i = 0; i < bytes; ++i) {
        f.put(static_cast<char>((v >> (8 * i)) & 0xFF));
    }
}

// Mono 16-bit square wave at half scale.
void write_wav(const std::filesystem::path& file, f32 seconds) {
    const auto    frames = static_cast<std::uint32_t>(seconds * kRate);
    std::ofstream f(file, std::ios::binary);
    f.write("RIFF", 4);
    put_le(f, 36 + frames * 2, 4);
    f.write("WAVEfmt ", 8);
    put_le(f, 16, 4);
    put_le(f, 1, 2);
    put_le(f, 1, 2);
    put_le(f, kRate, 4);
    put_le(f, kRate * 2, 4);
    put_le(f, 2, 2);
    put_le(f, 16, 2);
    f.write("data", 4);
    put_le(f, frames * 2, 4);
    for (std::uint32_t i = 0; i < frames; ++i) {
        put_le(f, static_cast<std::uint16_t>((i / 50) % 2 == 0 ? 16384 : -16384), 2);
    }
}

struct TempContent {
    std::filesystem::path root = std::filesystem::temp_directory_path() / "aether_audio_test";
    TempContent() {
        std::filesystem::create_directories(root);
        write_wav(root / "short.wav", 0.1f);
        write_wav(root / "tone.wav", 1.0f);
        write_wav(root / "long.wav", 12.0f);
        std::ofstream(root / "broken.wav") << "not audio";
    }
    AudioConfig config() const {
        AudioConfig c;
        c.content_root = root;
        c.output       = AudioOutput::Offline;
        return c;
    }
};

struct Level {
    f32 left  = 0.0f;
    f32 right = 0.0f;
    f32 peak() const { return std::max(left, right); }
};

// Renders `seconds` and returns the peaks of the last block (past any gain ramp).
Level render(AudioEngine& engine, f32 seconds = 0.05f) {
    constexpr u32    kBlock = 480;
    std::vector<f32> buffer(kBlock * 2);
    Level            level;
    for (u32 done = 0; done < static_cast<u32>(seconds * kRate); done += kBlock) {
        REQUIRE(engine.render(buffer) == kBlock);
        level = {};
        for (u32 i = 0; i < kBlock; ++i) {
            level.left  = std::max(level.left, std::abs(buffer[i * 2]));
            level.right = std::max(level.right, std::abs(buffer[i * 2 + 1]));
        }
    }
    return level;
}

PlayParams looping() {
    PlayParams p;
    p.loop = true;
    return p;
}

} // namespace

TEST_CASE("group names round-trip") {
    for (u32 i = 0; i < kAudioGroupCount; ++i) {
        const auto g = static_cast<AudioGroup>(i);
        CHECK(group_from_name(group_name(g)) == g);
    }
    CHECK_FALSE(group_from_name("voice").has_value());
}

TEST_CASE("one-shots finish, loops keep playing") {
    TempContent content;
    AudioEngine engine(content.config());
    CHECK_FALSE(engine.has_device());

    const SoundHandle once = engine.play("short.wav");
    const SoundHandle loop = engine.play("short.wav", looping());
    CHECK(engine.is_playing(once));
    CHECK(render(engine).peak() > 0.5f); // two voices at half scale
    render(engine, 0.3f);
    CHECK_FALSE(engine.is_playing(once));
    CHECK(engine.is_playing(loop));
    CHECK(render(engine).peak() == doctest::Approx(0.5f).epsilon(0.02));
    engine.update(0.016f);
    CHECK(engine.voice_count() == 1);
    engine.stop(loop);
    CHECK_FALSE(engine.is_alive(loop));
    CHECK(render(engine).peak() == 0.0f);
}

TEST_CASE("volume, group volume, pause and suspend") {
    TempContent content;
    AudioEngine engine(content.config());
    PlayParams  p = looping();
    p.volume      = 0.5f;
    const SoundHandle h = engine.play("tone.wav", p);
    CHECK(render(engine).peak() == doctest::Approx(0.25f).epsilon(0.02));
    engine.set_volume(h, 1.0f);
    CHECK(render(engine).peak() == doctest::Approx(0.5f).epsilon(0.02));

    engine.set_group_volume(AudioGroup::Sfx, 0.5f);
    CHECK(render(engine).peak() == doctest::Approx(0.25f).epsilon(0.02));
    engine.set_group_volume(AudioGroup::Master, 0.5f);
    CHECK(render(engine).peak() == doctest::Approx(0.125f).epsilon(0.02));
    engine.set_group_volume(AudioGroup::Music, 0.0f); // another group: no effect
    CHECK(render(engine).peak() == doctest::Approx(0.125f).epsilon(0.02));
    engine.set_group(h, AudioGroup::Music);
    CHECK(render(engine).peak() == 0.0f);
    engine.set_group(h, AudioGroup::Master);
    CHECK(render(engine).peak() == doctest::Approx(0.25f).epsilon(0.02));

    engine.set_paused(h, true);
    CHECK_FALSE(engine.is_playing(h));
    CHECK(engine.is_alive(h));
    CHECK(render(engine).peak() == 0.0f);
    engine.set_paused(h, false);
    CHECK(render(engine).peak() > 0.2f);

    engine.set_group_volume(AudioGroup::Sfx, 1.0f);
    engine.set_group_volume(AudioGroup::Master, 1.0f);
    engine.set_suspended(true);
    PlayParams preview;
    preview.preview             = true;
    const SoundHandle waiting   = engine.play("tone.wav", looping());
    CHECK(render(engine).peak() == 0.0f);
    const SoundHandle audible = engine.play("tone.wav", preview);
    CHECK(render(engine).peak() > 0.2f);
    engine.stop(audible);
    engine.set_suspended(false);
    CHECK(engine.is_playing(waiting));
}

TEST_CASE("3D sources attenuate with distance and pan") {
    TempContent content;
    AudioEngine engine(content.config());
    engine.set_listener(Vec3(0.0f), Vec3(0.0f, 0.0f, -1.0f));
    PlayParams p   = looping();
    p.min_distance = 1.0f;
    p.max_distance = 11.0f;
    p.position     = Vec3(0.0f, 0.0f, -1.0f);
    const SoundHandle h    = engine.play("tone.wav", p);
    const f32         near = render(engine, 0.1f).peak();
    CHECK(near > 0.1f);
    engine.set_position(h, Vec3(0.0f, 0.0f, -6.0f)); // half way through the linear fade
    CHECK(render(engine, 0.1f).peak() == doctest::Approx(near * 0.5f).epsilon(0.05));
    engine.set_position(h, Vec3(0.0f, 0.0f, -20.0f));
    CHECK(render(engine, 0.1f).peak() < 0.001f);
    engine.set_position(h, Vec3(3.0f, 0.0f, 0.0f)); // to the right
    const Level right = render(engine, 0.1f);
    CHECK(right.right > right.left * 1.5f);
    REQUIRE(engine.position(h).has_value());
    CHECK(engine.position(h)->x == doctest::Approx(3.0f));
    engine.set_spatial(h, false);
    CHECK(render(engine, 0.1f).left == doctest::Approx(0.5f).epsilon(0.02));
}

TEST_CASE("the voice limit steals by priority, then one-shots, then age") {
    TempContent content;
    AudioConfig config = content.config();
    config.max_voices  = 2;
    AudioEngine engine(config);

    const SoundHandle loop = engine.play("tone.wav", looping());
    const SoundHandle shot = engine.play("tone.wav");
    const SoundHandle next = engine.play("tone.wav");
    CHECK(engine.is_alive(loop));
    CHECK_FALSE(engine.is_alive(shot));
    CHECK(engine.is_alive(next));
    CHECK(engine.voice_count() == 2);
    engine.set_volume(shot, 0.0f); // stale handle: must not touch the voice that reused its slot
    engine.stop(shot);
    CHECK(engine.is_alive(next));

    PlayParams low;
    low.priority = -1;
    CHECK_FALSE(engine.play("tone.wav", low).is_valid());
    PlayParams high;
    high.priority = 5;
    const SoundHandle important = engine.play("tone.wav", high);
    CHECK(engine.is_alive(important));
    CHECK(engine.is_alive(loop));
    CHECK_FALSE(engine.is_alive(next));
}

TEST_CASE("missing, broken and escaping paths give inert handles") {
    TempContent content;
    AudioEngine engine(content.config());
    for (const char* path : { "nope.wav", "broken.wav", "../short.wav", "/etc/hostname", "" }) {
        CAPTURE(path);
        const SoundHandle h = engine.play(path);
        CHECK_FALSE(h.is_valid());
        CHECK_FALSE(engine.load(path).has_value());
        engine.stop(h);
        engine.set_position(h, Vec3(1.0f));
        CHECK_FALSE(engine.is_playing(h));
    }
    CHECK(engine.voice_count() == 0);
}

TEST_CASE("clips are cached; long ones stream") {
    TempContent content;
    AudioEngine engine(content.config());
    const auto  shorty = engine.load("tone.wav");
    REQUIRE(shorty.has_value());
    CHECK(shorty->duration == doctest::Approx(1.0f));
    CHECK(shorty->channels == 1);
    CHECK_FALSE(shorty->streamed);
    const auto longer = engine.load("long.wav");
    REQUIRE(longer.has_value());
    CHECK(longer->streamed);
    const SoundHandle h = engine.play("long.wav");
    CHECK(render(engine, 0.2f).peak() == doctest::Approx(0.5f).epsilon(0.02));
    CHECK(engine.is_playing(h));
}

TEST_CASE("the shipped sample sounds load") {
    AudioConfig c;
    c.content_root = std::filesystem::path(AE_TEST_CONTENT_DIR);
    c.output       = AudioOutput::Offline;
    AudioEngine engine(c);
    for (const char* name : { "hop", "hit", "coin", "click", "ambient_loop" }) {
        CAPTURE(name);
        const SoundHandle h = engine.play(std::string("sounds/") + name + ".wav");
        CHECK(h.is_valid());
        CHECK(render(engine, 0.03f).peak() > 0.01f);
        engine.stop(h);
    }
}

TEST_CASE("sources start, follow their entity and stop with it") {
    TempContent    content;
    AudioSubsystem audio(content.config());
    World          world;
    const Entity   emitter = world.create("Emitter");
    AudioSourceComponent c;
    c.clip = "tone.wav";
    c.loop = true;
    world.add<AudioSourceComponent>(emitter, c);
    const Entity silent = world.create("Silent");
    c.play_on_start     = false;
    world.add<AudioSourceComponent>(silent, c);

    scene::set_local_position(world, emitter, Vec3(1.0f, 2.0f, 3.0f));
    world.update_transforms();
    audio.sync(world);
    const SoundHandle voice = audio.source_voice(emitter);
    CHECK(audio.engine().is_playing(voice));
    CHECK_FALSE(audio.source_voice(silent).is_valid());
    CHECK(audio.engine().position(voice)->z == doctest::Approx(3.0f));

    scene::set_local_position(world, emitter, Vec3(4.0f, 0.0f, 0.0f));
    world.update_transforms();
    audio.sync(world);
    CHECK(audio.engine().position(voice)->x == doctest::Approx(4.0f));

    world.remove<AudioSourceComponent>(emitter);
    audio.sync(world);
    CHECK_FALSE(audio.engine().is_alive(voice));

    const Entity      carrier = world.create("Carrier");
    const SoundHandle shot    = audio.play_at(world, carrier, "tone.wav");
    const SoundHandle loop    = audio.play_at(world, carrier, "tone.wav", looping());
    world.destroy(carrier);
    audio.sync(world);
    CHECK(audio.engine().is_alive(shot));
    CHECK_FALSE(audio.engine().is_alive(loop));
    CHECK_FALSE(audio.play_at(world, carrier, "tone.wav").is_valid());

    audio.engine().set_group_volume(AudioGroup::Music, 0.2f);
    audio.on_shutdown();
    CHECK(audio.engine().voice_count() == 0);
    CHECK(audio.engine().group_volume(AudioGroup::Music) == 1.0f);
}

TEST_CASE("the default output works without a sound device and advances in real time") {
    TempContent content;
    AudioConfig config = content.config();
    config.output      = AudioOutput::Device;
    AudioEngine engine(config);
    const SoundHandle h = engine.play("short.wav");
    CHECK(h.is_valid());
    if (!engine.has_device()) { // CI: the silent fallback
        for (int i = 0; i < 30; ++i) {
            engine.update(1.0f / 60.0f);
        }
        CHECK_FALSE(engine.is_alive(h));
    }
}
