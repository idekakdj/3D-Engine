// game_lua_bindings.cpp — `ui.*`, `save.*` and `game.*` for scripts (see content/scripts/README.md).
#include "game_lua_bindings.h"

#if AE_WITH_SCRIPTING

#    include "aether/gameplay/game_subsystem.h"
#    include "aether/scripting/lua_integration.h"
#    include "game_ui.h"
#    include "save_game.h"

#    include <algorithm>
#    include <cmath>
#    include <cstdint>
#    include <limits>
#    include <string>
#    include <tuple>

namespace aether::gameplay {

namespace {

using scripting::raise_script_error;
using nlohmann::json;

bool is_nil(const sol::object& o) { return !o.valid() || o.get_type() == sol::type::lua_nil; }

f32 number_or_raise(lua_State* L, const sol::object& o, const char* what, f32 limit = 1.0e5f) {
    if (is_nil(o) || o.get_type() != sol::type::number || !std::isfinite(o.as<f64>())) {
        raise_script_error(L, std::string(what) + " must be a finite number");
    }
    return std::clamp(static_cast<f32>(std::clamp(o.as<f64>(), -1.0e30, 1.0e30)), -limit, limit);
}

// Strings and numbers (formatted as Lua would), cut to kMaxUiText.
std::string text_or_raise(lua_State* L, const sol::object& o, const char* what) {
    if (!is_nil(o) && (o.get_type() == sol::type::string || o.get_type() == sol::type::number)) {
        o.push(L);
        size_t      n = 0;
        const char* s = lua_tolstring(L, -1, &n);
        std::string out = ui_truncate(std::string_view(s, n));
        lua_pop(L, 1);
        return out;
    }
    raise_script_error(L, std::string(what) + " must be a string");
}

Vec4 color_or_raise(lua_State* L, const sol::object& o) {
    Vec4 c(1.0f);
    if (o.is<Vec3>()) {
        c = Vec4(o.as<Vec3>(), 1.0f);
    } else if (o.is<Vec4>()) {
        c = o.as<Vec4>();
    } else if (o.get_type() == sol::type::table) {
        const sol::table t = o.as<sol::table>();
        for (int i = 0; i < 4; ++i) {
            const sol::object v = t.get<sol::object>(i + 1);
            if (i < 3 || !is_nil(v)) {
                c[i] = number_or_raise(L, v, "ui: color component");
            }
        }
    } else {
        raise_script_error(L, "ui: color must be {r, g, b [, a]}, a Vec3 or a Vec4");
    }
    for (int i = 0; i < 4; ++i) {
        c[i] = std::isfinite(c[i]) ? std::clamp(c[i], 0.0f, 1.0f) : 1.0f;
    }
    return c;
}

Vec2 size_or_raise(lua_State* L, const sol::object& o) {
    Vec2 s(0.0f);
    if (o.is<Vec2>()) {
        s = o.as<Vec2>();
    } else if (o.get_type() == sol::type::number) {
        s = Vec2(number_or_raise(L, o, "ui: size"));
    } else if (o.get_type() == sol::type::table) {
        const sol::table t = o.as<sol::table>();
        s = Vec2(number_or_raise(L, t.get<sol::object>(1), "ui: width"),
                 number_or_raise(L, t.get<sol::object>(2), "ui: height"));
    } else {
        raise_script_error(L, "ui: size must be {width, height} or a Vec2");
    }
    if (!std::isfinite(s.x) || !std::isfinite(s.y)) {
        raise_script_error(L, "ui: size must be finite");
    }
    return glm::clamp(s, Vec2(0.0f), Vec2(1.0e4f));
}

// Fills `c` (which holds the element's defaults) from the options table.
void read_options(lua_State* L, const sol::object& opts, UiCommand& c) {
    if (is_nil(opts)) {
        return;
    }
    if (opts.get_type() != sol::type::table) {
        raise_script_error(L, "ui: options must be a table");
    }
    const sol::table t     = opts.as<sol::table>();
    auto             field = [&t](const char* key) { return t.get<sol::object>(key); };
    if (const sol::object o = field("anchor"); !is_nil(o)) {
        const auto a = o.get_type() == sol::type::string ? ui_anchor_from_name(o.as<std::string_view>()) : std::nullopt;
        if (!a) {
            raise_script_error(L, "ui: anchor must be 'top_left', 'top', 'top_right', 'left', 'center', 'right', "
                                  "'bottom_left', 'bottom' or 'bottom_right'");
        }
        c.anchor = *a;
    }
    if (const sol::object o = field("align"); !is_nil(o)) {
        const std::string_view a = o.get_type() == sol::type::string ? o.as<std::string_view>() : std::string_view{};
        if (a != "left" && a != "center" && a != "right") {
            raise_script_error(L, "ui: align must be 'left', 'center' or 'right'");
        }
        c.align = a == "left" ? UiAlign::Left : a == "center" ? UiAlign::Center : UiAlign::Right;
    }
    if (const sol::object o = field("x"); !is_nil(o)) {
        c.offset.x = number_or_raise(L, o, "ui: x");
    }
    if (const sol::object o = field("y"); !is_nil(o)) {
        c.offset.y = number_or_raise(L, o, "ui: y");
    }
    if (const sol::object o = field("size"); !is_nil(o)) {
        if (c.kind == UiKind::Text) {
            c.font_size = std::clamp(number_or_raise(L, o, "ui: size"), 1.0f, 512.0f);
        } else {
            c.size = size_or_raise(L, o);
        }
    }
    if (const sol::object o = field("font_size"); !is_nil(o)) {
        c.font_size = std::clamp(number_or_raise(L, o, "ui: font_size"), 1.0f, 512.0f);
    }
    if (const sol::object o = field("color"); !is_nil(o)) {
        c.color = color_or_raise(L, o);
    }
    if (const sol::object o = field("text_color"); !is_nil(o)) {
        c.text_color = color_or_raise(L, o);
    }
    if (const sol::object o = field("background"); !is_nil(o)) {
        c.background = color_or_raise(L, o);
    }
    if (const sol::object o = field("shadow"); !is_nil(o)) {
        c.shadow = o.get_type() != sol::type::boolean || o.as<bool>();
    }
}

// ---- save values <-> JSON ------------------------------------------------------------------------

bool valid_utf8(std::string_view s) {
    for (size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        const int  n = c < 0x80 ? 0 : (c >> 5) == 0x6 ? 1 : (c >> 4) == 0xE ? 2 : (c >> 3) == 0x1E ? 3 : -1;
        if (n < 0 || i + static_cast<size_t>(n) >= s.size()) {
            return false;
        }
        for (int k = 1; k <= n; ++k) {
            if ((static_cast<unsigned char>(s[i + static_cast<size_t>(k)]) & 0xC0) != 0x80) {
                return false;
            }
        }
        i += static_cast<size_t>(n) + 1;
    }
    return true;
}

// Returns an error text, or null. `budget` counts the values of one save.set.
const char* encode(const sol::object& o, json& out, u32 depth, u32& budget) {
    if (budget == 0) {
        return "value is too large";
    }
    --budget;
    switch (o.get_type()) {
    case sol::type::boolean: out = o.as<bool>(); return nullptr;
    case sol::type::number: {
        lua_State* L = o.lua_state();
        o.push(L);
        const bool integer = lua_isinteger(L, -1) != 0;
        lua_pop(L, 1);
        if (integer) {
            out = o.as<std::int64_t>();
        } else if (std::isfinite(o.as<f64>())) {
            out = o.as<f64>();
        } else {
            return "numbers must be finite";
        }
        return nullptr;
    }
    case sol::type::string: {
        const std::string_view s = o.as<std::string_view>();
        if (s.size() > kMaxSaveString || !valid_utf8(s)) {
            return "strings must be valid UTF-8 of at most 64 KiB";
        }
        out = std::string(s);
        return nullptr;
    }
    case sol::type::userdata: {
        if (!o.is<Vec3>()) {
            break;
        }
        const Vec3 v = o.as<Vec3>();
        if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) {
            return "vectors must be finite";
        }
        out = json{ { "$vec3", { v.x, v.y, v.z } } };
        return nullptr;
    }
    case sol::type::table: {
        if (depth >= kMaxSaveDepth / 3) { // a level can take three JSON levels ($map)
            return "tables are nested too deeply (or refer to themselves)";
        }
        const sol::table t = o.as<sol::table>();
        json             pairs = json::array();
        bool             strings_only = true;
        std::int64_t     count = 0, max_index = 0;
        bool             indices_only = true;
        for (const auto& [k, v] : t) {
            json key, value;
            if (k.get_type() != sol::type::string && k.get_type() != sol::type::number) {
                return "table keys must be strings or numbers";
            }
            if (const char* e = encode(k, key, depth + 1, budget)) {
                return e;
            }
            if (const char* e = encode(v, value, depth + 1, budget)) {
                return e;
            }
            ++count;
            if (key.is_number_integer() && key.get<std::int64_t>() >= 1) {
                max_index    = std::max(max_index, key.get<std::int64_t>());
                strings_only = false;
            } else {
                indices_only = false;
                strings_only = strings_only && key.is_string() && !key.get_ref<const std::string&>().starts_with('$');
            }
            pairs.push_back(json::array({ std::move(key), std::move(value) }));
        }
        if (count > 0 && indices_only && max_index == count) {
            out = json::array();
            out.get_ref<json::array_t&>().resize(static_cast<size_t>(count));
            for (json& p : pairs) {
                out[static_cast<size_t>(p[0].get<std::int64_t>() - 1)] = std::move(p[1]);
            }
        } else if (strings_only) {
            out = json::object();
            for (json& p : pairs) {
                out[p[0].get<std::string>()] = std::move(p[1]);
            }
        } else {
            out = json{ { "$map", std::move(pairs) } };
        }
        return nullptr;
    }
    default: break;
    }
    return "only booleans, numbers, strings, Vec3 and tables of those can be saved";
}

// Tolerates anything a hand-edited file may hold (nesting is bounded by SaveStore::read).
sol::object decode(sol::state_view lua, const json& j) {
    lua_State* L = lua.lua_state();
    switch (j.type()) {
    case json::value_t::boolean: return sol::make_object(L, j.get<bool>());
    case json::value_t::number_integer: return sol::make_object(L, j.get<std::int64_t>());
    case json::value_t::number_unsigned: {
        const auto u = j.get<std::uint64_t>();
        if (u <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
            return sol::make_object(L, static_cast<std::int64_t>(u));
        }
        return sol::make_object(L, static_cast<f64>(u));
    }
    case json::value_t::number_float: return sol::make_object(L, j.get<f64>());
    case json::value_t::string: return sol::make_object(L, j.get_ref<const std::string&>());
    case json::value_t::array: {
        sol::table t = lua.create_table();
        for (size_t i = 0; i < j.size(); ++i) {
            t.raw_set(static_cast<std::int64_t>(i) + 1, decode(lua, j[i]));
        }
        return t;
    }
    case json::value_t::object: {
        if (const auto v = j.find("$vec3"); v != j.end() && v->is_array() && v->size() == 3 && (*v)[0].is_number() &&
                                            (*v)[1].is_number() && (*v)[2].is_number()) {
            return sol::make_object(L, Vec3((*v)[0].get<f32>(), (*v)[1].get<f32>(), (*v)[2].get<f32>()));
        }
        sol::table t = lua.create_table();
        if (const auto m = j.find("$map"); m != j.end() && m->is_array()) {
            for (const json& p : *m) {
                if (p.is_array() && p.size() == 2 && (p[0].is_string() || p[0].is_number())) {
                    t.raw_set(decode(lua, p[0]), decode(lua, p[1]));
                }
            }
            return t;
        }
        for (const auto& [key, value] : j.items()) {
            t.raw_set(key, decode(lua, value));
        }
        return t;
    }
    default: return sol::make_object(L, sol::lua_nil);
    }
}

std::string key_or_raise(lua_State* L, const sol::object& o) {
    if (!is_nil(o) && o.get_type() == sol::type::string) {
        const std::string_view s = o.as<std::string_view>();
        if (!s.empty() && s.size() <= 128 && valid_utf8(s)) {
            return std::string(s);
        }
    }
    raise_script_error(L, "save: the key must be a string of 1..128 bytes");
}

std::string slot_or_raise(lua_State* L, const sol::object& o) {
    std::string name;
    if (!is_nil(o) && (o.get_type() == sol::type::string || o.get_type() == sol::type::number)) {
        name = sanitize_save_name(text_or_raise(L, o, "save: slot"));
    }
    if (name.empty()) {
        raise_script_error(L, "save: the slot must be a name (letters, digits, space, _ or -)");
    }
    return name;
}

} // namespace

void register_game_lua_bindings(scripting::ScriptVM& vm, GameSubsystem* game) {
    if (game == nullptr) {
        return;
    }
    vm.set_mouse_capture_hooks([game](bool captured) { game->request_mouse_capture(captured); },
                               [game]() { return game->mouse_captured(); });
    sol::state& lua = scripting::lua_state(vm);

    // ---- ui ------------------------------------------------------------------------------------------
    sol::table u = lua.create_table();
    u.set_function("text", [game](sol::this_state s, const sol::object& text, const sol::object& opts) {
        UiCommand c;
        c.kind = UiKind::Text;
        read_options(s, opts, c);
        c.text = text_or_raise(s, text, "ui.text: text");
        game->ui().push(std::move(c));
    });
    auto box = [game](lua_State* L, const sol::object& opts, UiKind kind, const Vec2& size, const Vec4& color) {
        UiCommand c;
        c.kind  = kind;
        c.size  = size;
        c.color = color;
        read_options(L, opts, c);
        game->ui().push(std::move(c));
    };
    u.set_function("rect", [box](sol::this_state s, const sol::object& opts) {
        box(s, opts, UiKind::Rect, Vec2(100.0f), Vec4(1.0f));
    });
    u.set_function("panel", [box](sol::this_state s, const sol::object& opts) {
        box(s, opts, UiKind::Panel, Vec2(400.0f, 300.0f), Vec4(0.05f, 0.07f, 0.11f, 0.8f));
    });
    u.set_function("bar", [game](sol::this_state s, const sol::object& value, const sol::object& opts) {
        UiCommand c;
        c.kind  = UiKind::Bar;
        c.size  = Vec2(320.0f, 24.0f);
        c.color = Vec4(0.25f, 0.8f, 0.45f, 1.0f);
        read_options(s, opts, c);
        c.value = std::clamp(number_or_raise(s, value, "ui.bar: value"), 0.0f, 1.0f);
        game->ui().push(std::move(c));
    });
    u.set_function("image", [game](sol::this_state s, const sol::object& path, const sol::object& opts) {
        UiCommand c;
        c.kind = UiKind::Image;
        read_options(s, opts, c);
        Vec2 natural(0.0f);
        c.texture = game->image(text_or_raise(s, path, "ui.image: path"), natural);
        if (c.size.x <= 0.0f || c.size.y <= 0.0f) {
            c.size = natural;
        }
        game->ui().push(std::move(c));
    });
    u.set_function("button", [game](sol::this_state s, const sol::object& label, const sol::object& opts) {
        UiCommand c;
        c.kind  = UiKind::Button;
        c.color = Vec4(0.16f, 0.40f, 0.78f, 1.0f);
        read_options(s, opts, c);
        c.text = text_or_raise(s, label, "ui.button: label");
        return game->ui().button(std::move(c));
    });
    u.set_function("size", [game]() {
        const Vec2 v = game->ui().virtual_size();
        return std::make_tuple(v.x, v.y);
    });
    scripting::register_module(vm, "ui", u);

    // ---- save ----------------------------------------------------------------------------------------
    sol::table sv = lua.create_table();
    sv.set_function("set", [game](sol::this_state s, const sol::object& key, const sol::object& value) {
        const std::string k = key_or_raise(s, key);
        if (is_nil(value)) {
            game->saves().erase_key(k);
            return;
        }
        json        j;
        u32         budget = 10000;
        const char* error  = encode(value, j, 0, budget);
        if (error == nullptr && !game->saves().set(k, std::move(j))) {
            error = "too many keys";
        }
        if (error != nullptr) {
            raise_script_error(s, std::string("save.set: ") + error);
        }
    });
    sv.set_function("get", [game](sol::this_state s, const sol::object& key, const sol::object& fallback) {
        const json* j = game->saves().get(key_or_raise(s, key));
        return j != nullptr ? decode(sol::state_view(s), *j) : fallback;
    });
    sv.set_function("has", [game](sol::this_state s, const sol::object& key) {
        return game->saves().get(key_or_raise(s, key)) != nullptr;
    });
    sv.set_function("delete", [game](sol::this_state s, const sol::object& key) {
        return game->saves().erase_key(key_or_raise(s, key));
    });
    sv.set_function("write", [game](sol::this_state s, const sol::object& slot) {
        return game->saves().write(slot_or_raise(s, slot));
    });
    sv.set_function("read", [game](sol::this_state s, const sol::object& slot) -> sol::object {
        if (game->saves().read(slot_or_raise(s, slot))) {
            return sol::make_object(s, true);
        }
        return sol::make_object(s, sol::lua_nil);
    });
    sv.set_function("erase", [game](sol::this_state s, const sol::object& slot) {
        return game->saves().erase_slot(slot_or_raise(s, slot));
    });
    sv.set_function("slots", [game](sol::this_state s) {
        sol::table out = sol::state_view(s).create_table();
        int        i   = 1;
        for (const std::string& name : game->saves().slots()) {
            out.raw_set(i++, name);
        }
        return out;
    });
    scripting::register_module(vm, "save", sv);

    // ---- game ----------------------------------------------------------------------------------------
    sol::table g = lua.create_table();
    g.set_function("load_scene", [game](sol::this_state s, const sol::object& path) {
        const auto r = game->request_load_scene(text_or_raise(s, path, "game.load_scene: path"));
        if (!r) {
            raise_script_error(s, "game.load_scene: " + r.error().message);
        }
    });
    g.set_function("restart", [game]() { game->request_restart(); });
    g.set_function("quit", [game]() { game->request_quit(); });
    g.set_function("time_scale", [game](sol::this_state s, const sol::object& scale) {
        if (!is_nil(scale)) {
            game->set_time_scale(number_or_raise(s, scale, "game.time_scale: scale"));
        }
        return game->time_scale();
    });
    g.set_function("name", [game]() { return game->game_name(); });
    scripting::register_module(vm, "game", g);
}

} // namespace aether::gameplay

#else

namespace aether::gameplay {
void register_game_lua_bindings(scripting::ScriptVM&, GameSubsystem*) {}
} // namespace aether::gameplay

#endif
