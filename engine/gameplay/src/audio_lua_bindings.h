// audio_lua_bindings.h — the script-side `audio` module (private to gameplay).
#pragma once

namespace aether::scripting {
class ScriptVM;
}
namespace aether::audio {
class AudioSubsystem;
}

namespace aether::gameplay {

// Publishes `audio` to scripts. No-op when `audio` is null or a module is missing.
void register_audio_lua_bindings(scripting::ScriptVM& vm, audio::AudioSubsystem* audio);

} // namespace aether::gameplay
