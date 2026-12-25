// game_lua_bindings.h — the script-side `ui`, `save` and `game` modules (private to gameplay).
#pragma once

namespace aether::scripting {
class ScriptVM;
}

namespace aether::gameplay {

class GameSubsystem;

// Publishes `ui`, `save` and `game` to scripts. No-op when `game` is null or scripting is missing.
void register_game_lua_bindings(scripting::ScriptVM& vm, GameSubsystem* game);

} // namespace aether::gameplay
