// terrain_lua_bindings.cpp — the `terrain` script table (see terrain_lua_bindings.h).
#include "terrain_lua_bindings.h"

#if AE_WITH_SCRIPTING

#include "aether/gameplay/terrain_scene.h"
#include "aether/scripting/lua_integration.h"
#include "aether/scripting/script_vm.h"

#include <cmath>

namespace aether::gameplay {

void register_terrain_lua_bindings(scripting::ScriptVM& vm) {
    sol::state&          lua    = scripting::lua_state(vm);
    scripting::ScriptVM* vm_ptr = &vm;
    sol::table           t      = lua.create_table();
    t.set_function("height", [vm_ptr](sol::this_state s, f32 x, f32 z) -> sol::object {
        if (std::isfinite(x) && std::isfinite(z)) {
            if (const auto terrain = find_terrain_at(vm_ptr->world(), x, z)) {
                return sol::make_object(s, terrain->height_at(x, z));
            }
        }
        return sol::make_object(s, sol::lua_nil);
    });
    t.set_function("normal", [vm_ptr](sol::this_state s, f32 x, f32 z) -> sol::object {
        if (std::isfinite(x) && std::isfinite(z)) {
            if (const auto terrain = find_terrain_at(vm_ptr->world(), x, z)) {
                return sol::make_object(s, terrain_normal_at(*terrain->data, terrain->params, x - terrain->origin.x,
                                                             z - terrain->origin.z));
            }
        }
        return sol::make_object(s, sol::lua_nil);
    });
    scripting::register_module(vm, "terrain", t);
}

} // namespace aether::gameplay

#else

namespace aether::gameplay {
void register_terrain_lua_bindings(scripting::ScriptVM&) {}
} // namespace aether::gameplay

#endif
