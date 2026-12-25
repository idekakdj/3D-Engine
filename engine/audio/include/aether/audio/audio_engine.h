// aether/audio/audio_engine.h — the mixer: clip cache, voices, groups and the 3D listener.
//
// Built on miniaudio (private). Formats: WAV, FLAC, MP3 and OGG Vorbis. Clips are addressed by
// a path relative to AudioConfig::content_root ("sounds/hop.wav"); absolute paths and paths
// that leave the root are refused. Short clips are decoded once and cached; clips longer than
// AudioConfig::stream_seconds are streamed from disk.
//
// No sound device: with AudioOutput::Device the engine falls back to a silent mixer (one info
// log, never an error) that update() advances in real time, so voices still start, move and
// finish. AudioOutput::Offline never touches a device; the caller pulls the mix with render().
//
// A file that is missing or cannot be decoded logs one warning per path and play() returns an
// invalid handle. Every call accepts invalid, stale or finished handles and ignores them.
//
// Units: positions are world space (right-handed, +Y up), distances in metres, volumes are
// linear gains (0 = silent, 1 = unchanged), pitch is a speed ratio.
//
// Thread-safety: all methods are thread-safe (one internal mutex). Mixing runs on miniaudio's
// device thread. load() and the first play() of a clip decode on the calling thread.
#pragma once

#include "aether/core/error.h"
#include "aether/core/handle.h"
#include "aether/core/math.h"
#include "aether/core/types.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

namespace aether::audio {

struct VoiceTag;
using SoundHandle = Handle<VoiceTag>;

// Master scales everything; a voice in Master bypasses the three sub-groups.
enum class AudioGroup : u8 { Master = 0, Music, Sfx, Ui };
inline constexpr u32 kAudioGroupCount = 4;

[[nodiscard]] const char*               group_name(AudioGroup group); // "master", "music", ...
[[nodiscard]] std::optional<AudioGroup> group_from_name(std::string_view name);

enum class AudioOutput : u8 {
    Device = 0, // default playback device, silent fallback without one
    Offline,    // no device: deterministic mixing through render()
};

struct AudioConfig {
    std::filesystem::path content_root; // empty => paths::content_dir()
    AudioOutput           output         = AudioOutput::Device;
    u32                   max_voices     = 64;
    u32                   sample_rate    = 48000; // Offline / fallback only; a device keeps its own
    f32                   stream_seconds = 10.0f;
};

struct PlayParams {
    f32                 volume = 1.0f;
    f32                 pitch  = 1.0f;
    bool                loop   = false;
    AudioGroup          group  = AudioGroup::Sfx;
    std::optional<Vec3> position;             // set => 3D (panned and attenuated)
    f32                 min_distance = 1.0f;  // full volume up to here
    f32                 max_distance = 50.0f; // linear fade to silence here
    i32                 priority = 0;         // voice stealing: lower goes first
    bool                preview  = false;     // tool sound: keeps playing while suspended
};

struct ClipInfo {
    f32  duration    = 0.0f; // seconds; 0 when the decoder cannot tell
    u32  channels    = 0;
    u32  sample_rate = 0;
    bool streamed    = false;
};

class AudioEngine {
public:
    explicit AudioEngine(AudioConfig config = {});
    ~AudioEngine();

    AudioEngine(const AudioEngine&)            = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    [[nodiscard]] bool has_device() const; // false: silent fallback or Offline

    // Loads (and caches) a clip ahead of its first play.
    Result<ClipInfo> load(std::string_view path);

    // Starts a voice. At the voice limit the voice with the lowest priority is stolen (one-shots
    // before loops, then the oldest); if every voice outranks `params`, nothing plays.
    SoundHandle play(std::string_view path, const PlayParams& params = {});

    void stop(SoundHandle sound);
    void stop_all(bool include_preview = true);

    void set_paused(SoundHandle sound, bool paused);
    void set_volume(SoundHandle sound, f32 volume);
    void set_pitch(SoundHandle sound, f32 pitch);
    void set_loop(SoundHandle sound, bool loop);
    void set_position(SoundHandle sound, const Vec3& position); // makes the voice 3D
    void set_spatial(SoundHandle sound, bool spatial);
    void set_distance_range(SoundHandle sound, f32 min_distance, f32 max_distance);
    void set_group(SoundHandle sound, AudioGroup group);

    // True while the voice exists (playing or paused) and has not finished.
    [[nodiscard]] bool is_alive(SoundHandle sound) const;
    // True while audible in principle: alive, not paused and not suspended.
    [[nodiscard]] bool is_playing(SoundHandle sound) const;
    [[nodiscard]] std::optional<Vec3> position(SoundHandle sound) const; // nullopt for 2D
    [[nodiscard]] u32  voice_count() const; // live voices

    // Pauses every non-preview voice (play-in-editor Pause); new ones wait until resumed.
    void set_suspended(bool suspended);

    void              set_group_volume(AudioGroup group, f32 volume);
    [[nodiscard]] f32 group_volume(AudioGroup group) const;

    void set_listener(const Vec3& position, const Vec3& forward, const Vec3& up = Vec3(0.0f, 1.0f, 0.0f));

    // Once per frame: releases finished voices and advances the silent fallback by `dt`.
    void update(f32 dt);

    // Offline / fallback only: mixes the next out.size()/2 interleaved stereo frames into `out`.
    // Returns the frames written (0 when a device owns the mix).
    u32 render(std::span<f32> out);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace aether::audio
