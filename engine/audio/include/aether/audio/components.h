// aether/audio/components.h — the ECS component played by AudioSubsystem.
#pragma once

#include "aether/audio/audio_engine.h"
#include "aether/core/reflect.h"
#include "aether/core/types.h"

#include <string>

namespace aether::audio {

// A sound emitter. Plays only while the simulation runs; spatial sources follow their entity.
// Edits apply to the running voice; changing `clip` restarts it.
struct AudioSourceComponent {
    std::string clip; // relative to content/, e.g. "sounds/hop.wav"
    f32         volume        = 1.0f;
    f32         pitch         = 1.0f;
    bool        loop          = false;
    bool        play_on_start = true;
    bool        spatial       = true;
    f32         min_distance  = 1.0f;
    f32         max_distance  = 50.0f;
    AudioGroup  group         = AudioGroup::Sfx;

    AE_REFLECT(AudioSourceComponent,
        AE_FIELD(clip), AE_FIELD(volume), AE_FIELD(pitch), AE_FIELD(loop), AE_FIELD(play_on_start),
        AE_FIELD(spatial), AE_FIELD(min_distance), AE_FIELD(max_distance))
};

} // namespace aether::audio
