// audio_lua_bindings.cpp — `audio.*` for scripts (see content/scripts/README.md).
#include "audio_lua_bindings.h"

#if AE_WITH_SCRIPTING && AE_WITH_AUDIO

#    include "aether/audio/audio_subsystem.h"
#    include "aether/scene/world.h"
#    include "aether/scripting/lua_integration.h"

#    include <cmath>
#    include <string>

namespace aether::gameplay {

namespace {

using scripting::raise_script_error;

// The userdata scripts hold. Invalid or finished handles ignore every call.
struct LuaSound {
    audio::AudioSubsystem* system = nullptr;
    audio::SoundHandle     handle;
};

f32 number_field(lua_State* L, const sol::table& t, const char* key, f32 fallback) {
    const sol::object o = t.get<sol::object>(key);
    if (!o.valid() || o.get_type() == sol::type::lua_nil) {
        return fallback;
    }
    if (o.get_type() != sol::type::number || !std::isfinite(o.as<f64>())) {
        raise_script_error(L, std::string("audio: '") + key + "' must be a finite number");
    }
    return static_cast<f32>(o.as<f64>());
}

audio::AudioGroup group_or_raise(lua_State* L, const sol::object& o) {
    if (o.get_type() == sol::type::string) {
        if (const auto group = audio::group_from_name(o.as<std::string_view>())) {
            return *group;
        }
    }
    raise_script_error(L, "audio: group must be 'master', 'music', 'sfx' or 'ui'");
}

audio::PlayParams read_params(lua_State* L, const sol::object& opts) {
    audio::PlayParams p;
    if (!opts.valid() || opts.get_type() == sol::type::lua_nil) {
        return p;
    }
    if (opts.get_type() != sol::type::table) {
        raise_script_error(L, "audio: options must be a table");
    }
    const sol::table t = opts.as<sol::table>();
    p.volume       = number_field(L, t, "volume", p.volume);
    p.pitch        = number_field(L, t, "pitch", p.pitch);
    p.min_distance = number_field(L, t, "min_distance", p.min_distance);
    p.max_distance = number_field(L, t, "max_distance", p.max_distance);
    const sol::object loop = t.get<sol::object>("loop");
    p.loop                 = loop.valid() && loop.get_type() == sol::type::boolean && loop.as<bool>();
    const sol::object group = t.get<sol::object>("group");
    if (group.valid() && group.get_type() != sol::type::lua_nil) {
        p.group = group_or_raise(L, group);
    }
    const sol::object position = t.get<sol::object>("position");
    if (position.valid() && position.get_type() != sol::type::lua_nil) {
        if (!position.is<Vec3>()) {
            raise_script_error(L, "audio: 'position' must be a Vec3");
        }
        p.position = position.as<Vec3>();
    }
    return p;
}

} // namespace

void register_audio_lua_bindings(scripting::ScriptVM& vm, audio::AudioSubsystem* system) {
    if (system == nullptr) {
        return;
    }
    sol::state&          lua    = scripting::lua_state(vm);
    scripting::ScriptVM* vm_ptr = &vm;

    lua.new_usertype<LuaSound>(
        "SoundHandle", sol::no_constructor,
        "stop", [](const LuaSound& s) { s.system->engine().stop(s.handle); },
        "set_volume", [](const LuaSound& s, f32 v) { s.system->engine().set_volume(s.handle, v); },
        "set_pitch", [](const LuaSound& s, f32 v) { s.system->engine().set_pitch(s.handle, v); },
        "set_position", [](const LuaSound& s, const Vec3& v) { s.system->engine().set_position(s.handle, v); },
        "playing", [](const LuaSound& s) { return s.system->engine().is_playing(s.handle); });
    lua.set("SoundHandle", sol::lua_nil);
    // Scripts must not reach the shared metatable (as for the VM's own usertypes).
    {
        lua_State*        L      = lua.lua_state();
        const sol::object sample = sol::make_object(L, LuaSound{});
        sample.push(L);
        if (lua_getmetatable(L, -1) != 0) {
            lua_pushboolean(L, 0);
            lua_setfield(L, -2, "__metatable");
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
    }

    sol::table a = lua.create_table();
    a.set_function("play", [system](sol::this_state s, std::string_view path, const sol::object& opts) {
        return LuaSound{ system, system->engine().play(path, read_params(s, opts)) };
    });
    a.set_function("play_at", [system, vm_ptr](sol::this_state s, const sol::object& entity, std::string_view path,
                                               const sol::object& opts) {
        const auto e = scripting::entity_from_lua(entity);
        if (!e || *e == kNullEntity) {
            raise_script_error(s, "audio.play_at: expected an Entity");
        }
        return LuaSound{ system, system->play_at(vm_ptr->world(), *e, path, read_params(s, opts)) };
    });
    a.set_function("set_group_volume", [system](sol::this_state s, const sol::object& group, f32 volume) {
        system->engine().set_group_volume(group_or_raise(s, group), volume);
    });
    a.set_function("group_volume", [system](sol::this_state s, const sol::object& group) {
        return system->engine().group_volume(group_or_raise(s, group));
    });
    scripting::register_module(vm, "audio", a);
}

} // namespace aether::gameplay

#else

namespace aether::gameplay {
void register_audio_lua_bindings(scripting::ScriptVM&, audio::AudioSubsystem*) {}
} // namespace aether::gameplay

#endif
