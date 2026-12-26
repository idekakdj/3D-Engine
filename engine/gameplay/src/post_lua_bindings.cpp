// post_lua_bindings.cpp — see post_lua_bindings.h. Field names are those of the scene file.
#include "post_lua_bindings.h"

#if AE_WITH_SCRIPTING

#include "post_fields.h"

#include "aether/gameplay/components.h"
#include "aether/scene/visibility.h"
#include "aether/scene/world.h"
#include "aether/scripting/lua_integration.h"
#include "aether/scripting/script_vm.h"

#include <cmath>
#include <string>

namespace aether::gameplay {

namespace {

PostProcessComponent* active_post(World& w) {
    for (const auto [e, pp] : w.registry().view<PostProcessComponent>().each()) {
        if (pp.enabled && scene::is_visible_in_hierarchy(w, e)) {
            return &pp;
        }
    }
    return nullptr;
}

const PostField* field_named(const std::string& name) {
    for (const PostField& f : post_fields()) {
        if (name == f.name) {
            return &f;
        }
    }
    return nullptr;
}

} // namespace

void register_post_lua_bindings(scripting::ScriptVM& vm) {
    sol::state&          lua    = scripting::lua_state(vm);
    scripting::ScriptVM* vm_ptr = &vm;
    sol::table           t      = lua.create_table();
    t.set_function("get", [vm_ptr](sol::this_state s, const std::string& name) -> sol::object {
        const PostProcessComponent* pp = active_post(vm_ptr->world());
        const PostField*            f  = field_named(name);
        if (pp == nullptr || f == nullptr) {
            return sol::make_object(s, sol::lua_nil);
        }
        if (f->flag != nullptr) {
            return sol::make_object(s, pp->settings.*f->flag);
        }
        if (f->number != nullptr) {
            return sol::make_object(s, pp->settings.*f->number);
        }
        return sol::make_object(s, pp->settings.*f->vector);
    });
    // false: no component, an unknown name or a value of the wrong type.
    t.set_function("set", [vm_ptr](const std::string& name, const sol::object& value) -> bool {
        PostProcessComponent* pp = active_post(vm_ptr->world());
        const PostField*      f  = field_named(name);
        if (pp == nullptr || f == nullptr) {
            return false;
        }
        if (f->flag != nullptr) {
            if (!value.is<bool>()) {
                return false;
            }
            pp->settings.*f->flag = value.as<bool>();
        } else if (f->number != nullptr) {
            if (value.get_type() != sol::type::number || !std::isfinite(value.as<f32>())) {
                return false;
            }
            pp->settings.*f->number = value.as<f32>();
        } else {
            if (!value.is<Vec3>()) {
                return false;
            }
            const Vec3 v = value.as<Vec3>();
            if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) {
                return false;
            }
            pp->settings.*f->vector = v;
        }
        return true;
    });
    scripting::register_module(vm, "post", t);
}

} // namespace aether::gameplay

#else

namespace aether::gameplay {
void register_post_lua_bindings(scripting::ScriptVM&) {}
} // namespace aether::gameplay

#endif
