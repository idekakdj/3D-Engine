// post_lua_bindings.h — the `post` script table: get(name) / set(name, value) on the scene's first
// visible, enabled PostProcessComponent. Private header.
#pragma once

namespace aether::scripting {
class ScriptVM;
}

namespace aether::gameplay {
void register_post_lua_bindings(scripting::ScriptVM& vm);
} // namespace aether::gameplay
