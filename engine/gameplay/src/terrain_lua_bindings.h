// terrain_lua_bindings.h — PRIVATE: terrain.height(x, z) -> number | nil and
// terrain.normal(x, z) -> Vec3 | nil for scripts (world coordinates). Main thread only.
#pragma once

namespace aether::scripting {
class ScriptVM;
}

namespace aether::gameplay {
void register_terrain_lua_bindings(scripting::ScriptVM& vm);
} // namespace aether::gameplay
