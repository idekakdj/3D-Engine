// aether/audio/audio_subsystem.h — engine subsystem that owns the AudioEngine.
//
// Register it as a Simulation subsystem. Frame integration:
//   on_startup     create the AudioEngine (kept until destruction)
//   on_update      start / update / stop AudioSourceComponent voices; move attached sounds
//   on_end_frame   release finished voices (also runs while the simulation is paused)
//   on_shutdown    stop every voice (editor Stop, world reload) and reset group volumes
// The host sets the listener from the active camera and suspends audio while paused.
//
// Thread affinity: main thread only.
#pragma once

#include "aether/audio/audio_engine.h"
#include "aether/audio/components.h"
#include "aether/core/subsystem.h"
#include "aether/scene/entity.h"

#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace aether::audio {

class AudioSubsystem final : public ISubsystem {
public:
    explicit AudioSubsystem(AudioConfig config = {});
    ~AudioSubsystem() override;

    AudioSubsystem(const AudioSubsystem&)            = delete;
    AudioSubsystem& operator=(const AudioSubsystem&) = delete;

    [[nodiscard]] const char* name() const override { return "Audio"; }

    void on_startup(EngineContext& ctx) override;
    void on_shutdown() override;
    void on_update(FrameContext& ctx) override;
    void on_end_frame(FrameContext& ctx) override;

    [[nodiscard]] AudioEngine& engine(); // created on first use

    // Synchronizes sources and attached sounds with `world` (what on_update does).
    void sync(World& world);

    // Plays at the entity's world position and follows it. When the entity is destroyed a
    // one-shot finishes where it was and a loop stops.
    SoundHandle play_at(World& world, Entity entity, std::string_view path, PlayParams params = {});

    // The voice started for an entity's AudioSourceComponent (invalid if none).
    [[nodiscard]] SoundHandle source_voice(Entity entity) const;

    // Editor "Preview": the source's clip once, 2D, audible while the simulation is stopped.
    void preview(const AudioSourceComponent& source);
    void stop_preview();

private:
    struct Source {
        SoundHandle voice;
        std::string clip;
        bool        seen = false;
    };
    struct Attached {
        SoundHandle voice;
        Entity      entity = kNullEntity;
        bool        loop   = false;
    };

    AudioConfig                        config_;
    std::unique_ptr<AudioEngine>       engine_;
    World*                             world_ = nullptr;
    std::unordered_map<Entity, Source> sources_;
    std::vector<Attached>              attached_;
    SoundHandle                        preview_;
};

} // namespace aether::audio
