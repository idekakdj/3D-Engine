// audio_subsystem.cpp — AudioSourceComponent playback and entity-attached sounds.
#include "aether/audio/audio_subsystem.h"

#include "aether/scene/world.h"

#include <utility>

namespace aether::audio {

namespace {
Vec3 world_position(const World& world, Entity e) { return Vec3(world.world_matrix(e)[3]); }
} // namespace

AudioSubsystem::AudioSubsystem(AudioConfig config) : config_(std::move(config)) {}
AudioSubsystem::~AudioSubsystem() = default;

AudioEngine& AudioSubsystem::engine() {
    if (!engine_) {
        engine_ = std::make_unique<AudioEngine>(config_);
    }
    return *engine_;
}

void AudioSubsystem::on_startup(EngineContext& ctx) {
    world_ = ctx.world;
    (void)engine();
}

void AudioSubsystem::on_shutdown() {
    if (engine_) {
        engine_->stop_all();
        for (u32 i = 0; i < kAudioGroupCount; ++i) {
            engine_->set_group_volume(static_cast<AudioGroup>(i), 1.0f);
        }
    }
    sources_.clear();
    attached_.clear();
    preview_ = {};
    world_   = nullptr;
}

void AudioSubsystem::on_update(FrameContext& ctx) {
    if (ctx.engine != nullptr && ctx.engine->world != nullptr) {
        sync(*ctx.engine->world);
    }
}

void AudioSubsystem::on_end_frame(FrameContext& ctx) {
    if (engine_) {
        engine_->update(ctx.time.unscaled_delta);
    }
}

void AudioSubsystem::sync(World& world) {
    world_          = &world;
    AudioEngine& au = engine();
    for (auto& [entity, source] : sources_) {
        source.seen = false;
    }
    for (const Entity e : world.view<AudioSourceComponent>()) {
        const AudioSourceComponent& c = world.get<AudioSourceComponent>(e);
        const auto [it, added]        = sources_.try_emplace(e);
        Source& s                     = it->second;
        s.seen                        = true;
        if (added || s.clip != c.clip) {
            au.stop(s.voice);
            s.voice = {};
            s.clip  = c.clip;
            if (c.play_on_start && !c.clip.empty()) {
                PlayParams p;
                p.volume       = c.volume;
                p.pitch        = c.pitch;
                p.loop         = c.loop;
                p.group        = c.group;
                p.min_distance = c.min_distance;
                p.max_distance = c.max_distance;
                if (c.spatial) {
                    p.position = world_position(world, e);
                }
                s.voice = au.play(c.clip, p);
            }
            continue;
        }
        au.set_volume(s.voice, c.volume);
        au.set_pitch(s.voice, c.pitch);
        au.set_loop(s.voice, c.loop);
        au.set_group(s.voice, c.group);
        au.set_distance_range(s.voice, c.min_distance, c.max_distance);
        au.set_spatial(s.voice, c.spatial);
        if (c.spatial) {
            au.set_position(s.voice, world_position(world, e));
        }
    }
    std::erase_if(sources_, [&au](const auto& entry) {
        if (entry.second.seen) {
            return false;
        }
        au.stop(entry.second.voice);
        return true;
    });
    std::erase_if(attached_, [&au, &world](const Attached& a) {
        if (!au.is_alive(a.voice)) {
            return true;
        }
        if (!world.valid(a.entity)) {
            if (a.loop) {
                au.stop(a.voice);
            }
            return true;
        }
        au.set_position(a.voice, world_position(world, a.entity));
        return false;
    });
}

SoundHandle AudioSubsystem::play_at(World& world, Entity entity, std::string_view path, PlayParams params) {
    if (!world.valid(entity)) {
        return {};
    }
    params.position         = world_position(world, entity);
    const SoundHandle voice = engine().play(path, params);
    if (voice.is_valid()) {
        attached_.push_back(Attached{ voice, entity, params.loop });
    }
    return voice;
}

SoundHandle AudioSubsystem::source_voice(Entity entity) const {
    const auto it = sources_.find(entity);
    return it != sources_.end() ? it->second.voice : SoundHandle{};
}

void AudioSubsystem::preview(const AudioSourceComponent& source) {
    stop_preview();
    PlayParams p;
    p.volume  = source.volume;
    p.pitch   = source.pitch;
    p.group   = source.group;
    p.preview = true;
    preview_  = engine().play(source.clip, p);
}

void AudioSubsystem::stop_preview() {
    if (engine_) {
        engine_->stop(preview_);
    }
    preview_ = {};
}

} // namespace aether::audio
