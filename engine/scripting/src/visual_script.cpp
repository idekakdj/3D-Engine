// visual_script.cpp — node library, graph editing, JSON and the graph -> Lua compiler (ADR-0018).
#include "aether/scripting/visual_script.h"

#include "aether/core/paths_ext.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <format>
#include <fstream>
#include <functional>
#include <set>

namespace aether::scripting {

using json = nlohmann::json;

// =================================================================================================
// node library
// =================================================================================================
const char* pin_type_name(PinType t) noexcept {
    switch (t) {
    case PinType::Exec: return "exec";
    case PinType::Bool: return "bool";
    case PinType::Number: return "number";
    case PinType::Vector: return "vector";
    case PinType::String: return "string";
    case PinType::Entity: return "entity";
    case PinType::Any: return "any";
    }
    return "exec";
}

namespace {
PinType pin_type_from_name(std::string_view s) {
    for (PinType t : { PinType::Exec, PinType::Bool, PinType::Number, PinType::Vector, PinType::String,
                       PinType::Entity, PinType::Any }) {
        if (s == pin_type_name(t)) {
            return t;
        }
    }
    return PinType::Number;
}

PinDef exec(const char* name) { return PinDef{ name, PinType::Exec, 0.0 }; }
PinDef num(const char* name, f64 v = 0.0) { return PinDef{ name, PinType::Number, v }; }
PinDef boolean(const char* name, bool v = false) { return PinDef{ name, PinType::Bool, v }; }
PinDef vec(const char* name, Vec3 v = Vec3(0.0f)) { return PinDef{ name, PinType::Vector, v }; }
PinDef str(const char* name, const char* v = "") { return PinDef{ name, PinType::String, std::string(v) }; }
PinDef ent(const char* name) { return PinDef{ name, PinType::Entity, 0.0 }; }
PinDef any(const char* name) { return PinDef{ name, PinType::Any, std::string() }; }

// Palette / menu order of the categories.
constexpr std::string_view kCategories[] = { "Events", "Flow",  "Actions", "Variables", "Entity", "Physics", "Audio", "Effects",
                                             "Time",   "Input", "Math",    "Logic",     "Vector", "Text",
                                             "UI",     "Save",  "Game" };

std::vector<NodeDef> build_library() {
    std::vector<NodeDef> l;
    auto add = [&](const char* type, const char* title, const char* cat, const char* help, std::vector<PinDef> in,
                   std::vector<PinDef> out, bool var = false) {
        l.push_back(NodeDef{ type, title, cat, help, std::move(in), std::move(out), var });
    };
    // ---- events ----
    add("event.start", "On Start", "Events", "Runs once when the entity starts.", {}, { exec("then") });
    add("event.update", "On Update", "Events", "Runs every frame (use Delta Time for smooth motion).", {},
        { exec("then") });
    add("event.key_pressed", "On Key Pressed", "Events", "Runs in the frame a key goes down.", { str("key", "space") },
        { exec("then") });
    add("event.key_released", "On Key Released", "Events", "Runs in the frame a key goes up.", { str("key", "space") },
        { exec("then") });
    add("event.custom", "On Event", "Events", "Runs when any script emits this event name; 'value' is its payload.",
        { str("name", "my_event") }, { exec("then"), any("value") });
    add("event.timer", "Every N Seconds", "Events", "Runs repeatedly on a timer.", { num("seconds", 1.0) },
        { exec("then") });
    add("event.fixed_update", "On Fixed Update", "Events", "Runs every physics step (fixed rate).", {},
        { exec("then") });
    add("event.destroy", "On Destroy", "Events", "Runs when the entity or its script goes away.", {},
        { exec("then") });
    add("event.mouse_pressed", "On Mouse Pressed", "Events", "Runs in the frame a mouse button goes down.",
        { str("button", "left") }, { exec("then") });
    add("event.collision_begin", "On Collision Begin", "Events", "Runs when this entity starts touching another body.",
        {}, { exec("then"), ent("other"), vec("point"), num("speed") });
    add("event.collision_end", "On Collision End", "Events", "Runs when this entity stops touching another body.", {},
        { exec("then"), ent("other") });
    add("event.trigger_enter", "On Trigger Enter", "Events",
        "Runs when a body enters this trigger (sensor), or when this entity enters one.", {},
        { exec("then"), ent("other") });
    add("event.trigger_exit", "On Trigger Exit", "Events", "Runs when a body leaves this trigger, or this entity leaves one.",
        {}, { exec("then"), ent("other") });
    // ---- flow ----
    add("flow.branch", "Branch", "Flow", "Continues on True or False.", { exec("in"), boolean("condition", true) },
        { exec("true"), exec("false") });
    add("flow.sequence", "Sequence", "Flow", "Runs the outputs one after another.", { exec("in") },
        { exec("then 1"), exec("then 2"), exec("then 3") });
    add("flow.delay", "Delay", "Flow", "Continues after a number of seconds.", { exec("in"), num("seconds", 1.0) },
        { exec("then") });
    add("flow.for_loop", "For Loop", "Flow", "Runs 'body' once per whole number from first to last, then 'done'.",
        { exec("in"), num("first", 1.0), num("last", 10.0) }, { exec("body"), num("index"), exec("done") });
    add("flow.while", "While", "Flow", "Runs 'body' while the condition is true (stops after 10000 rounds).",
        { exec("in"), boolean("condition") }, { exec("body"), exec("done") });
    add("flow.for_each_child", "For Each Child", "Flow", "Runs 'body' once per direct child of the target.",
        { exec("in"), ent("target") }, { exec("body"), ent("child"), num("index"), exec("done") });
    add("flow.do_once", "Do Once", "Flow", "Lets execution through once, until 'reset' runs.",
        { exec("in"), exec("reset") }, { exec("then") });
    add("flow.gate", "Gate", "Flow", "Passes 'in' only while open ('open', 'close' and 'toggle' change that).",
        { exec("in"), exec("open"), exec("close"), exec("toggle"), boolean("start_open", true) }, { exec("then") });
    add("flow.flip_flop", "Flip Flop", "Flow", "Alternates between 'a' and 'b'.", { exec("in") },
        { exec("a"), exec("b") });
    add("flow.retrigger_delay", "Retriggerable Delay", "Flow",
        "Continues after the delay; running it again restarts the wait.", { exec("in"), num("seconds", 1.0) },
        { exec("then") });
    add("flow.cooldown", "Cooldown", "Flow", "Passes at most once per period; otherwise runs 'blocked'.",
        { exec("in"), num("seconds", 1.0) }, { exec("then"), exec("blocked") });
    add("util.reroute", "Reroute", "Flow", "A dot that only bends a wire (double-click a wire to add one).",
        { any("in") }, { any("out") });
    // ---- actions ----
    add("action.print", "Print", "Actions", "Writes a value to the log / console.", { exec("in"), any("value") },
        { exec("then") });
    add("action.set_position", "Set Position", "Actions", "Sets the local position.",
        { exec("in"), ent("target"), vec("position") }, { exec("then") });
    add("action.set_world_position", "Set World Position", "Actions", "Sets the position in world space.",
        { exec("in"), ent("target"), vec("position") }, { exec("then") });
    add("action.translate", "Move By", "Actions", "Adds an offset to the local position.",
        { exec("in"), ent("target"), vec("offset", Vec3(0.0f, 1.0f, 0.0f)) }, { exec("then") });
    add("action.rotate", "Rotate", "Actions", "Rotates around an axis (degrees) in the local frame.",
        { exec("in"), ent("target"), vec("axis", Vec3(0.0f, 1.0f, 0.0f)), num("degrees", 90.0) }, { exec("then") });
    add("action.move_over_time", "Move By Over Time", "Actions",
        "Smoothly moves by an offset over some seconds; 'finished' runs at the end ('then' continues at once).",
        { exec("in"), ent("target"), vec("offset", Vec3(0.0f, 1.0f, 0.0f)), num("seconds", 0.5), boolean("ease", true) },
        { exec("then"), exec("finished") });
    add("action.move_to_over_time", "Move To Over Time", "Actions",
        "Smoothly moves to a local position over some seconds; 'finished' runs at the end.",
        { exec("in"), ent("target"), vec("position"), num("seconds", 0.5), boolean("ease", true) },
        { exec("then"), exec("finished") });
    add("action.rotate_over_time", "Rotate Over Time", "Actions",
        "Smoothly rotates around an axis (degrees) over some seconds; 'finished' runs at the end.",
        { exec("in"), ent("target"), vec("axis", Vec3(0.0f, 1.0f, 0.0f)), num("degrees", 90.0), num("seconds", 1.0),
          boolean("ease", true) },
        { exec("then"), exec("finished") });
    add("action.set_scale", "Set Scale", "Actions", "Sets the local scale.",
        { exec("in"), ent("target"), vec("scale", Vec3(1.0f)) }, { exec("then") });
    add("action.set_visible", "Set Visible", "Actions", "Shows or hides the entity and its children.",
        { exec("in"), ent("target"), boolean("visible", true) }, { exec("then") });
    add("action.look_at", "Look At", "Actions", "Points the entity's forward (-Z) at a position.",
        { exec("in"), ent("target"), vec("position") }, { exec("then") });
    add("action.spawn", "Spawn Entity", "Actions", "Creates an empty entity (add components from scripts or prefabs).",
        { exec("in"), str("name", "Spawned"), vec("position") }, { exec("then"), ent("entity") });
    add("action.destroy", "Destroy Entity", "Actions", "Destroys the entity and its children.", { exec("in"), ent("target") },
        { exec("then") });
    add("action.emit_event", "Emit Event", "Actions", "Triggers On Event nodes (in every script) with this name.",
        { exec("in"), str("name", "my_event"), any("payload") }, { exec("then") });
    add("action.set_light_color", "Set Light Color", "Actions", "Sets the color of the entity's light.",
        { exec("in"), ent("target"), vec("color", Vec3(1.0f)) }, { exec("then") });
    add("action.set_light_intensity", "Set Light Intensity", "Actions", "Sets the intensity of the entity's light.",
        { exec("in"), ent("target"), num("intensity", 100.0) }, { exec("then") });
    add("action.burst_particles", "Burst Particles", "Effects", "Emits particles from the entity's particle emitter at once.",
        { exec("in"), ent("target"), num("count", 30.0) }, { exec("then") });
    add("action.play_particles", "Play Particles", "Effects", "Starts (or restarts) the entity's particle emitter.",
        { exec("in"), ent("target") }, { exec("then") });
    add("action.stop_particles", "Stop Particles", "Effects", "Stops emitting; live particles fade out.",
        { exec("in"), ent("target") }, { exec("then") });
    add("action.set_name", "Set Name", "Actions", "Renames the entity.", { exec("in"), ent("target"), str("name", "Entity") },
        { exec("then") });
    add("action.set_tag", "Set Tag", "Actions", "Sets the entity's numeric tag.", { exec("in"), ent("target"), num("tag") },
        { exec("then") });
    add("action.clone", "Clone Entity", "Actions",
        "Copies an entity with its children and components (use a template; cloning Self on start never ends).",
        { exec("in"), ent("source"), vec("position") }, { exec("then"), ent("entity") });
    add("action.apply_impulse", "Apply Impulse", "Physics", "Kicks a dynamic rigid body.",
        { exec("in"), ent("target"), vec("impulse", Vec3(0.0f, 5.0f, 0.0f)) }, { exec("then") });
    add("action.set_velocity", "Set Velocity", "Physics", "Sets the velocity of a body or character.",
        { exec("in"), ent("target"), vec("velocity") }, { exec("then") });
    add("data.get_velocity", "Get Velocity", "Physics", "The linear velocity of a body or character.", { ent("target") },
        { vec("velocity") });
    add("action.raycast", "Raycast", "Physics", "Casts a ray; runs 'hit' or 'miss'. 'ignore' is skipped (Self).",
        { exec("in"), vec("origin"), vec("direction", Vec3(0.0f, -1.0f, 0.0f)), num("distance", 10.0), ent("ignore") },
        { exec("hit"), exec("miss"), ent("entity"), vec("point"), vec("normal"), num("distance") });
    add("action.play_sound", "Play Sound", "Audio", "Plays a sound file from the content folder.",
        { exec("in"), str("path", "sounds/click.wav"), num("volume", 1.0) }, { exec("then") });
    add("data.get_name", "Get Name", "Entity", "The entity's name.", { ent("target") }, { str("name") });
    add("data.get_tag", "Get Tag", "Entity", "The entity's numeric tag (0 if none).", { ent("target") }, { num("tag") });
    add("data.is_valid", "Is Valid", "Entity", "True if the entity exists.", { ent("target") }, { boolean("valid") });
    add("action.set_variable", "Set Variable", "Variables", "Stores a value in a graph variable.",
        { exec("in"), any("value") }, { exec("then") }, true);
    // ---- data ----
    add("data.get_variable", "Get Variable", "Variables", "Reads a graph variable.", {}, { any("value") }, true);
    add("data.self", "Self", "Entity", "The entity this script is attached to.", {}, { ent("entity") });
    add("data.find_entity", "Find Entity", "Entity", "The first entity with this name (nil if none).",
        { str("name", "Entity") }, { ent("entity") });
    add("data.get_position", "Get Position", "Entity", "Local position.", { ent("target") }, { vec("position") });
    add("data.get_world_position", "Get World Position", "Entity", "World position.", { ent("target") },
        { vec("position") });
    add("data.forward", "Get Forward", "Entity", "World-space forward (-Z) direction.", { ent("target") },
        { vec("direction") });
    add("data.delta_time", "Delta Time", "Time", "Seconds since the last frame.", {}, { num("seconds") });
    add("data.time", "Time", "Time", "Seconds since the scripts started.", {}, { num("seconds") });
    add("input.key_down", "Is Key Down", "Input", "True while the key is held.", { str("key", "space") },
        { boolean("down") });
    add("input.axis", "Key Axis", "Input", "+1 / -1 / 0 from two keys (e.g. d / a).",
        { str("positive", "d"), str("negative", "a") }, { num("value") });
    add("input.capture_mouse", "Capture Mouse", "Input",
        "Hides and locks the cursor for mouse look (false gives it back). In the editor, click the Viewport first; Esc releases.",
        { exec("in"), boolean("captured", true) }, { exec("then") });
    add("input.mouse_captured", "Is Mouse Captured", "Input", "True while the game has the mouse.", {},
        { boolean("captured") });
    add("input.mouse_delta", "Mouse Delta", "Input", "Mouse movement this frame in pixels (x right, y down).", {},
        { num("x"), num("y") });
    add("math.add", "Add", "Math", "a + b", { num("a"), num("b") }, { num("result") });
    add("math.subtract", "Subtract", "Math", "a - b", { num("a"), num("b") }, { num("result") });
    add("math.multiply", "Multiply", "Math", "a x b", { num("a", 1.0), num("b", 1.0) }, { num("result") });
    add("math.divide", "Divide", "Math", "a / b", { num("a", 1.0), num("b", 1.0) }, { num("result") });
    add("math.sin", "Sine", "Math", "sin(radians)", { num("radians") }, { num("result") });
    add("math.cos", "Cosine", "Math", "cos(radians)", { num("radians") }, { num("result") });
    add("math.abs", "Absolute", "Math", "|value|", { num("value") }, { num("result") });
    add("math.min", "Min", "Math", "The smaller of a and b.", { num("a"), num("b") }, { num("result") });
    add("math.max", "Max", "Math", "The larger of a and b.", { num("a"), num("b") }, { num("result") });
    add("math.clamp", "Clamp", "Math", "value limited to min..max.", { num("value"), num("min"), num("max", 1.0) },
        { num("result") });
    add("math.lerp", "Lerp", "Math", "a + (b - a) x t", { num("a"), num("b", 1.0), num("t", 0.5) }, { num("result") });
    add("math.random", "Random Range", "Math", "A random number between min and max.", { num("min"), num("max", 1.0) },
        { num("result") });
    add("math.modulo", "Modulo", "Math", "The remainder of a / b.", { num("a"), num("b", 1.0) }, { num("result") });
    add("math.power", "Power", "Math", "a to the power b.", { num("a", 2.0), num("b", 2.0) }, { num("result") });
    add("math.round", "Round", "Math", "The nearest whole number.", { num("value") }, { num("result") });
    add("math.floor", "Floor", "Math", "Rounds down.", { num("value") }, { num("result") });
    add("math.ceil", "Ceil", "Math", "Rounds up.", { num("value") }, { num("result") });
    add("math.select", "Select Number", "Math", "condition ? a : b", { boolean("condition", true), num("a", 1.0), num("b") },
        { num("result") });
    add("math.random_bool", "Random Bool", "Math", "True with the given chance (0..1).", { num("chance", 0.5) },
        { boolean("result") });
    add("compare.greater", "Greater", "Logic", "a > b", { num("a"), num("b") }, { boolean("result") });
    add("compare.less", "Less", "Logic", "a < b", { num("a"), num("b") }, { boolean("result") });
    add("compare.equal", "Equal", "Logic", "a == b", { num("a"), num("b") }, { boolean("result") });
    add("logic.and", "And", "Logic", "a and b", { boolean("a", true), boolean("b", true) }, { boolean("result") });
    add("logic.or", "Or", "Logic", "a or b", { boolean("a"), boolean("b") }, { boolean("result") });
    add("logic.not", "Not", "Logic", "not a", { boolean("a") }, { boolean("result") });
    add("vector.make", "Make Vector", "Vector", "A vector from x, y, z.", { num("x"), num("y"), num("z") },
        { vec("vector") });
    add("vector.break", "Break Vector", "Vector", "The x, y, z of a vector.", { vec("vector") },
        { num("x"), num("y"), num("z") });
    add("vector.add", "Add Vectors", "Vector", "a + b", { vec("a"), vec("b") }, { vec("result") });
    add("vector.subtract", "Subtract Vectors", "Vector", "a - b", { vec("a"), vec("b") }, { vec("result") });
    add("vector.scale", "Scale Vector", "Vector", "vector x number", { vec("vector", Vec3(1.0f)), num("scale", 1.0) },
        { vec("result") });
    add("vector.length", "Vector Length", "Vector", "Length of a vector.", { vec("vector") }, { num("length") });
    add("vector.normalize", "Normalize", "Vector", "Unit-length direction.", { vec("vector", Vec3(0.0f, 1.0f, 0.0f)) },
        { vec("result") });
    add("vector.distance", "Distance", "Vector", "Distance between two points.", { vec("a"), vec("b") },
        { num("distance") });
    add("vector.lerp", "Lerp Vectors", "Vector", "a + (b - a) x t", { vec("a"), vec("b"), num("t", 0.5) },
        { vec("result") });
    add("vector.direction", "Direction To", "Vector", "Unit direction from one point to another.",
        { vec("from"), vec("to") }, { vec("direction") });
    add("vector.select", "Select Vector", "Vector", "condition ? a : b", { boolean("condition", true), vec("a"), vec("b") },
        { vec("result") });
    add("text.format_number", "Number To Text", "Text", "A number with a fixed count of decimals.",
        { num("value"), num("decimals", 0.0) }, { str("text") });
    add("text.join", "Join Text", "Text", "a followed by b (any values).", { any("a"), any("b") }, { str("text") });
    // ---- ui (immediate mode: run every frame, from On Update) ----
    add("ui.text", "Draw Text", "UI", "Text on screen for this frame (run it from On Update). x / y offset from the anchor.",
        { exec("in"), any("text"), str("anchor", "top_left"), num("x", 32.0), num("y", 24.0), num("size", 36.0),
          vec("color", Vec3(1.0f)) },
        { exec("then") });
    add("ui.bar", "Draw Bar", "UI", "A progress bar (value 0..1) for this frame.",
        { exec("in"), num("value", 1.0), str("anchor", "top_left"), num("x", 32.0), num("y", 72.0), num("width", 320.0),
          num("height", 24.0), vec("color", Vec3(0.25f, 0.8f, 0.45f)) },
        { exec("then") });
    add("ui.panel", "Draw Panel", "UI", "A rounded backdrop for this frame; draw it before what goes on top.",
        { exec("in"), str("anchor", "center"), num("x"), num("y"), num("width", 400.0), num("height", 300.0),
          vec("color", Vec3(0.05f, 0.07f, 0.11f)), num("opacity", 0.8) },
        { exec("then") });
    add("ui.image", "Draw Image", "UI", "A picture from the content folder for this frame (width / height 0 = its own size).",
        { exec("in"), str("path", "textures/icon.png"), str("anchor", "top_left"), num("x"), num("y"), num("width"),
          num("height"), vec("color", Vec3(1.0f)) },
        { exec("then") });
    add("ui.button", "Button", "UI", "A button for this frame; 'clicked' runs when it is clicked, then 'then' always.",
        { exec("in"), str("label", "OK"), str("anchor", "center"), num("x"), num("y"), num("width", 240.0),
          num("height", 64.0), num("font_size", 36.0), vec("color", Vec3(0.16f, 0.4f, 0.78f)) },
        { exec("then"), exec("clicked") });
    // ---- save ----
    add("save.set", "Save Value", "Save", "Stores a value under a key (in memory until Write Save).",
        { exec("in"), str("key", "score"), any("value") }, { exec("then") });
    add("save.get", "Load Value", "Save", "The stored value of a key, else 'default' (typed numbers and true / false count).",
        { str("key", "score"), any("default") }, { any("value") });
    add("save.has", "Has Saved Value", "Save", "True if the key holds a value.", { str("key", "score") },
        { boolean("has") });
    add("save.write", "Write Save", "Save", "Writes every stored value to a save slot.", { exec("in"), str("slot", "slot1") },
        { exec("then") });
    add("save.read", "Read Save", "Save", "Loads a save slot; 'failed' if it is missing or unreadable.",
        { exec("in"), str("slot", "slot1") }, { exec("success"), exec("failed") });
    // ---- game ----
    add("game.restart", "Restart Game", "Game", "Reloads the running scene before the next frame.", { exec("in") },
        { exec("then") });
    add("game.load_scene", "Load Scene", "Game", "Switches to another scene before the next frame.",
        { exec("in"), str("path", "scenes/level2.aescene") }, { exec("then") });
    add("game.quit", "Quit Game", "Game", "Exits the game (in the editor: stops Play).", { exec("in") }, { exec("then") });
    add("game.time_scale", "Set Time Scale", "Game", "Simulation speed: 0 pauses (menus still work), 1 is normal.",
        { exec("in"), num("scale", 1.0) }, { exec("then") });
    add("game.name", "Get Game Name", "Game", "The project's name.", {}, { str("name") });
    auto rank = [](const NodeDef& d) { return std::find(std::begin(kCategories), std::end(kCategories), d.category); };
    std::stable_sort(l.begin(), l.end(), [&](const NodeDef& a, const NodeDef& b) { return rank(a) < rank(b); });
    return l;
}

const PinDef* find_pin(const std::vector<PinDef>& pins, std::string_view name) {
    for (const PinDef& p : pins) {
        if (p.name == name) {
            return &p;
        }
    }
    return nullptr;
}

bool valid_identifier(std::string_view s) {
    if (s.empty() || !(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_')) {
        return false;
    }
    return std::all_of(s.begin(), s.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; });
}
} // namespace

const std::vector<NodeDef>& node_library() {
    static const std::vector<NodeDef> lib = build_library();
    return lib;
}

const NodeDef* find_node_def(std::string_view type) {
    for (const NodeDef& d : node_library()) {
        if (d.type == type) {
            return &d;
        }
    }
    return nullptr;
}

GraphValue default_value(PinType t) {
    switch (t) {
    case PinType::Bool: return false;
    case PinType::Vector: return Vec3(0.0f);
    case PinType::String:
    case PinType::Any: return std::string();
    default: return 0.0;
    }
}

bool pins_compatible(PinType from, PinType to) noexcept {
    if (from == PinType::Exec || to == PinType::Exec) {
        return from == to;
    }
    return from == to || to == PinType::Any || from == PinType::Any;
}

// =================================================================================================
// graph editing
// =================================================================================================
GraphNode* VisualGraph::find(u32 id) {
    for (GraphNode& n : nodes) {
        if (n.id == id) {
            return &n;
        }
    }
    return nullptr;
}

const GraphNode* VisualGraph::find(u32 id) const { return const_cast<VisualGraph*>(this)->find(id); }

u32 VisualGraph::next_id() const {
    u32 m = 0;
    for (const GraphNode& n : nodes) {
        m = std::max(m, n.id);
    }
    return m + 1;
}

u32 VisualGraph::add_node(std::string_view type, Vec2 position) {
    const NodeDef* def = find_node_def(type);
    if (def == nullptr) {
        return 0;
    }
    GraphNode n;
    n.id = next_id();
    n.type = std::string(type);
    n.position = position;
    for (const PinDef& p : def->inputs) {
        if (p.type != PinType::Exec && p.type != PinType::Entity && type != kRerouteType) {
            n.values[p.name] = p.value;
        }
    }
    if (def->uses_variable && !variables.empty()) {
        n.variable = variables.front().name;
    }
    nodes.push_back(std::move(n));
    return nodes.back().id;
}

void VisualGraph::remove_node(u32 id) {
    std::erase_if(nodes, [&](const GraphNode& n) { return n.id == id; });
    std::erase_if(links, [&](const GraphLink& l) { return l.from_node == id || l.to_node == id; });
}

const GraphVariable* VisualGraph::find_variable(std::string_view name) const {
    for (const GraphVariable& v : variables) {
        if (v.name == name) {
            return &v;
        }
    }
    return nullptr;
}

PinType VisualGraph::pin_type(const GraphNode& node, std::string_view pin, bool output) const {
    const NodeDef* def = find_node_def(node.type);
    if (def == nullptr) {
        return PinType::Exec;
    }
    const PinDef* p = find_pin(output ? def->outputs : def->inputs, pin);
    if (p == nullptr) {
        return PinType::Exec;
    }
    if (node.type == kRerouteType) {
        return reroute_type(node.id);
    }
    if (def->uses_variable && p->type == PinType::Any) {
        const GraphVariable* v = find_variable(node.variable);
        return v != nullptr ? v->type : PinType::Any;
    }
    return p->type;
}

PinType VisualGraph::reroute_type(u32 id) const {
    // Upstream to the first real output...
    u32 head = id;
    for (usize i = 0; i <= nodes.size(); ++i) {
        const GraphLink* l = input_link(head, "in");
        const GraphNode* src = l != nullptr ? find(l->from_node) : nullptr;
        if (src == nullptr) {
            break;
        }
        if (src->type != kRerouteType) {
            return pin_type(*src, l->from_pin, true);
        }
        head = src->id;
    }
    // ...else the first real input downstream.
    std::vector<u32> open{ head };
    std::set<u32>    seen;
    while (!open.empty()) {
        const u32 cur = open.back();
        open.pop_back();
        if (!seen.insert(cur).second) {
            continue;
        }
        for (const GraphLink& l : links) {
            const GraphNode* to = l.from_node == cur ? find(l.to_node) : nullptr;
            if (to == nullptr) {
                continue;
            }
            if (to->type == kRerouteType) {
                open.push_back(to->id);
            } else {
                return pin_type(*to, l.to_pin, false);
            }
        }
    }
    return PinType::Any;
}

const GraphLink* VisualGraph::data_source(u32 node, std::string_view pin) const {
    const GraphLink* l = input_link(node, pin);
    for (usize i = 0; l != nullptr && i <= nodes.size(); ++i) {
        const GraphNode* src = find(l->from_node);
        if (src == nullptr || src->type != kRerouteType) {
            return l;
        }
        l = input_link(src->id, "in");
    }
    return nullptr;
}

const GraphLink* VisualGraph::input_link(u32 node, std::string_view pin) const {
    for (const GraphLink& l : links) {
        if (l.to_node == node && l.to_pin == pin) {
            return &l;
        }
    }
    return nullptr;
}

const GraphLink* VisualGraph::output_link(u32 node, std::string_view pin) const {
    for (const GraphLink& l : links) {
        if (l.from_node == node && l.from_pin == pin) {
            return &l;
        }
    }
    return nullptr;
}

void VisualGraph::disconnect_input(u32 node, std::string_view pin) {
    std::erase_if(links, [&](const GraphLink& l) { return l.to_node == node && l.to_pin == pin; });
}

bool VisualGraph::connect(u32 from_node, std::string_view from_pin, u32 to_node, std::string_view to_pin) {
    const GraphNode* a = find(from_node);
    const GraphNode* b = find(to_node);
    if (a == nullptr || b == nullptr || from_node == to_node) {
        return false;
    }
    const NodeDef* da = find_node_def(a->type);
    const NodeDef* db = find_node_def(b->type);
    if (da == nullptr || db == nullptr || find_pin(da->outputs, from_pin) == nullptr ||
        find_pin(db->inputs, to_pin) == nullptr) {
        return false;
    }
    const PinType ta = pin_type(*a, from_pin, true);
    PinType       tb = pin_type(*b, to_pin, false);
    bool          ok = pins_compatible(ta, tb) || (a->type == kRerouteType && ta == PinType::Any);
    if (b->type == kRerouteType) {
        // What matters is what the reroute feeds (its current source is about to be replaced),
        // and the new wire must not close a ring of reroutes.
        ok = true;
        std::vector<u32> open{ to_node };
        std::set<u32>    seen;
        tb = PinType::Any;
        while (!open.empty()) {
            const u32 cur = open.back();
            open.pop_back();
            if (cur == from_node) {
                return false;
            }
            if (!seen.insert(cur).second) {
                continue;
            }
            for (const GraphLink& l : links) {
                const GraphNode* to = l.from_node == cur ? find(l.to_node) : nullptr;
                if (to == nullptr) {
                    continue;
                }
                if (to->type == kRerouteType) {
                    open.push_back(to->id);
                } else {
                    const PinType want = pin_type(*to, l.to_pin, false);
                    ok = ok && (pins_compatible(ta, want) || (a->type == kRerouteType && ta == PinType::Any));
                }
            }
        }
    }
    if (!ok) {
        return false;
    }
    if (ta == PinType::Exec || tb == PinType::Exec) {
        // An exec output drives exactly one node (exec inputs accept many wires).
        std::erase_if(links, [&](const GraphLink& l) { return l.from_node == from_node && l.from_pin == from_pin; });
        if (b->type == kRerouteType) { // drop data sources a reroute may still have
            std::erase_if(links, [&](const GraphLink& l) {
                const GraphNode* src = l.to_node == to_node ? find(l.from_node) : nullptr;
                return src != nullptr && pin_type(*src, l.from_pin, true) != PinType::Exec &&
                       pin_type(*src, l.from_pin, true) != PinType::Any;
            });
        }
    } else {
        disconnect_input(to_node, to_pin); // a data input reads exactly one wire
    }
    links.push_back(GraphLink{ from_node, std::string(from_pin), to_node, std::string(to_pin) });
    return true;
}

VisualGraph make_starter_graph() {
    VisualGraph g;
    const u32   update = g.add_node("event.update", Vec2(40.0f, 60.0f));
    const u32   rotate = g.add_node("action.rotate", Vec2(300.0f, 40.0f));
    const u32   dt = g.add_node("data.delta_time", Vec2(40.0f, 200.0f));
    const u32   mul = g.add_node("math.multiply", Vec2(40.0f, 280.0f));
    g.find(mul)->values["a"] = 90.0;
    g.connect(update, "then", rotate, "in");
    g.connect(dt, "seconds", mul, "b");
    g.connect(mul, "result", rotate, "degrees");
    return g;
}

// =================================================================================================
// JSON
// =================================================================================================
namespace {
json value_to_json(const GraphValue& v) {
    return std::visit(
        [](const auto& x) -> json {
            using T = std::decay_t<decltype(x)>;
            if constexpr (std::is_same_v<T, Vec3>) {
                return json::array({ x.x, x.y, x.z });
            } else {
                return json(x);
            }
        },
        v);
}

GraphValue value_from_json(const json& j, PinType hint) {
    if (j.is_boolean()) {
        return j.get<bool>();
    }
    if (j.is_number()) {
        return j.get<f64>();
    }
    if (j.is_string()) {
        return j.get<std::string>();
    }
    if (j.is_array() && j.size() == 3 && j[0].is_number() && j[1].is_number() && j[2].is_number()) {
        return Vec3(j[0].get<f32>(), j[1].get<f32>(), j[2].get<f32>());
    }
    return default_value(hint);
}
} // namespace

std::string graph_to_json(const VisualGraph& g) {
    json vars = json::array();
    for (const GraphVariable& v : g.variables) {
        vars.push_back({ { "name", v.name }, { "type", pin_type_name(v.type) }, { "value", value_to_json(v.value) } });
    }
    json nodes = json::array();
    for (const GraphNode& n : g.nodes) {
        json values = json::object();
        for (const auto& [k, v] : n.values) {
            values[k] = value_to_json(v);
        }
        json jn = { { "id", n.id }, { "type", n.type }, { "pos", json::array({ n.position.x, n.position.y }) },
                    { "values", std::move(values) } };
        if (!n.variable.empty()) {
            jn["variable"] = n.variable;
        }
        nodes.push_back(std::move(jn));
    }
    json links = json::array();
    for (const GraphLink& l : g.links) {
        links.push_back({ { "from", json::array({ l.from_node, l.from_pin }) }, { "to", json::array({ l.to_node, l.to_pin }) } });
    }
    json doc = { { "format", "aether.graph" }, { "version", 1 }, { "variables", std::move(vars) },
                 { "nodes", std::move(nodes) }, { "links", std::move(links) } };
    if (!g.comments.empty()) {
        json comments = json::array();
        for (const GraphComment& c : g.comments) {
            comments.push_back({ { "id", c.id }, { "pos", json::array({ c.position.x, c.position.y }) },
                                 { "size", json::array({ c.size.x, c.size.y }) }, { "title", c.title } });
        }
        doc["comments"] = std::move(comments);
    }
    return doc.dump(2) + "\n";
}

Result<VisualGraph> graph_from_json(std::string_view text) {
    const json doc = json::parse(text.begin(), text.end(), nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) {
        return make_error<VisualGraph>(ErrorCode::InvalidArgument, "visual script: not valid JSON");
    }
    if (doc.value("format", std::string()) != "aether.graph") {
        return make_error<VisualGraph>(ErrorCode::InvalidArgument, "visual script: not an aether.graph document");
    }
    if (doc.value("version", 0) != 1) {
        return make_error<VisualGraph>(ErrorCode::InvalidArgument, "visual script: unsupported version");
    }
    VisualGraph g;
    try {
        const json variables = doc.value("variables", json::array());
        const json nodes = doc.value("nodes", json::array());
        const json links = doc.value("links", json::array());
        for (const json& jv : variables) {
            GraphVariable v;
            v.name = jv.at("name").get<std::string>();
            v.type = pin_type_from_name(jv.value("type", std::string("number")));
            v.value = value_from_json(jv.value("value", json()), v.type);
            g.variables.push_back(std::move(v));
        }
        for (const json& jn : nodes) {
            GraphNode n;
            n.id = jn.at("id").get<u32>();
            n.type = jn.at("type").get<std::string>();
            const json pos = jn.value("pos", json::array({ 0.0, 0.0 }));
            if (pos.is_array() && pos.size() == 2) {
                n.position = Vec2(pos[0].get<f32>(), pos[1].get<f32>());
            }
            const NodeDef* def = find_node_def(n.type);
            const json values = jn.value("values", json::object()); // keep alive while iterating items()
            for (const auto& [k, v] : values.items()) {
                const PinDef* p = def != nullptr ? find_pin(def->inputs, k) : nullptr;
                n.values[k] = value_from_json(v, p != nullptr ? p->type : PinType::Number);
            }
            n.variable = jn.value("variable", std::string());
            g.nodes.push_back(std::move(n));
        }
        for (const json& jl : links) {
            GraphLink l;
            l.from_node = jl.at("from").at(0).get<u32>();
            l.from_pin = jl.at("from").at(1).get<std::string>();
            l.to_node = jl.at("to").at(0).get<u32>();
            l.to_pin = jl.at("to").at(1).get<std::string>();
            g.links.push_back(std::move(l));
        }
        const json comments = doc.value("comments", json::array());
        for (const json& jc : comments) {
            GraphComment c;
            c.id = jc.at("id").get<u32>();
            const json pos = jc.value("pos", json::array({ 0.0, 0.0 }));
            const json size = jc.value("size", json::array({ 300.0, 200.0 }));
            if (pos.is_array() && pos.size() == 2) {
                c.position = Vec2(pos[0].get<f32>(), pos[1].get<f32>());
            }
            if (size.is_array() && size.size() == 2) {
                c.size = Vec2(size[0].get<f32>(), size[1].get<f32>());
            }
            c.title = jc.value("title", std::string("Comment"));
            g.comments.push_back(std::move(c));
        }
    } catch (const json::exception& e) {
        return make_error<VisualGraph>(ErrorCode::InvalidArgument, std::format("visual script: {}", e.what()));
    }
    return g;
}

Result<VisualGraph> load_graph(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return make_error<VisualGraph>(ErrorCode::NotFound, std::format("cannot open '{}'", paths::to_utf8(path)));
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return graph_from_json(text);
}

Result<void> save_graph(const VisualGraph& graph, const std::filesystem::path& path) {
    const std::string path_utf8 = paths::to_utf8(path);
    std::error_code   ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::filesystem::path tmp = path;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        const std::string text = graph_to_json(graph);
        if (!out.write(text.data(), static_cast<std::streamsize>(text.size()))) {
            return make_error(ErrorCode::IoError, std::format("cannot write '{}'", path_utf8));
        }
    }
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        return make_error(ErrorCode::IoError, std::format("cannot replace '{}'", path_utf8));
    }
    return {};
}

// =================================================================================================
// compiler
// =================================================================================================
namespace {
std::string lua_string(std::string_view s) {
    std::string out = "\"";
    for (const char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                out += std::format("\\{:03}", static_cast<int>(static_cast<unsigned char>(c)));
            } else {
                out += c;
            }
        }
    }
    return out + "\"";
}

std::string lua_number(f64 v) {
    if (!std::isfinite(v)) {
        return "0";
    }
    std::string s = std::format("{}", v);
    if (s.find_first_of(".eEn") == std::string::npos) {
        s += ".0"; // graph numbers are floats in Lua too (1.0, not the integer 1)
    }
    return s;
}

std::string lua_literal(const GraphValue& v) {
    return std::visit(
        [](const auto& x) -> std::string {
            using T = std::decay_t<decltype(x)>;
            if constexpr (std::is_same_v<T, bool>) {
                return x ? "true" : "false";
            } else if constexpr (std::is_same_v<T, f64>) {
                return lua_number(x);
            } else if constexpr (std::is_same_v<T, Vec3>) {
                return std::format("Vec3({}, {}, {})", lua_number(x.x), lua_number(x.y), lua_number(x.z));
            } else {
                return lua_string(x);
            }
        },
        v);
}

// Literal of the right kind for a pin (coerces a stored value of the wrong kind).
std::string typed_literal(const GraphValue& v, PinType t) {
    switch (t) {
    case PinType::Bool: return std::holds_alternative<bool>(v) ? lua_literal(v) : "false";
    case PinType::Number: return std::holds_alternative<f64>(v) ? lua_literal(v) : "0.0";
    case PinType::Vector: return std::holds_alternative<Vec3>(v) ? lua_literal(v) : "Vec3(0, 0, 0)";
    case PinType::String: return std::holds_alternative<std::string>(v) ? lua_literal(v) : lua_string("");
    default: return lua_literal(v);
    }
}

// A literal typed into an Any input of a save node: numbers and true / false keep their type.
std::string value_literal(const GraphValue& v) {
    const std::string* s = std::get_if<std::string>(&v);
    if (s == nullptr) {
        return lua_literal(v);
    }
    if (*s == "true" || *s == "false") {
        return *s;
    }
    f64        n = 0.0;
    const auto end = s->data() + s->size();
    const auto r = std::from_chars(s->data(), end, n);
    if (r.ec == std::errc() && r.ptr == end && std::isfinite(n)) {
        return lua_number(n);
    }
    return lua_string(*s);
}

class Compiler {
public:
    Compiler(const VisualGraph& g, GraphCompileResult& r, const GraphCompileOptions& options)
        : g_(g), r_(r), options_(options) {}

    void error(u32 node, std::string msg) {
        for (const GraphError& e : r_.errors) {
            if (e.node == node && e.message == msg) {
                return;
            }
        }
        r_.errors.push_back(GraphError{ node, std::move(msg) });
    }

    const NodeDef* def(const GraphNode& n) {
        const NodeDef* d = find_node_def(n.type);
        if (d == nullptr) {
            error(n.id, std::format("unknown node type '{}'", n.type));
        }
        return d;
    }

    std::string title(const GraphNode& n) {
        const NodeDef* d = find_node_def(n.type);
        return d != nullptr ? d->title : n.type;
    }

    // Expression of a data input: its wire, else its literal (entity inputs: Self).
    std::string input(const GraphNode& n, std::string_view pin, int depth) {
        if (const GraphLink* l = g_.data_source(n.id, pin)) {
            const GraphNode* src = g_.find(l->from_node);
            if (src == nullptr) {
                error(n.id, std::format("'{}' is wired to a missing node", pin));
                return "nil";
            }
            return output(*src, l->from_pin, depth + 1);
        }
        const PinType t = g_.pin_type(n, pin, false);
        if (t == PinType::Entity) {
            return "self.entity";
        }
        const auto it = n.values.find(std::string(pin));
        const GraphValue v = it != n.values.end() ? it->second : default_value(t);
        return typed_literal(v, t == PinType::Any ? PinType::String : t);
    }

    std::string value_input(const GraphNode& n, std::string_view pin, int depth) {
        if (g_.data_source(n.id, pin) != nullptr) {
            return input(n, pin, depth);
        }
        const auto it = n.values.find(std::string(pin));
        return value_literal(it != n.values.end() ? it->second : GraphValue(std::string()));
    }

    // Expression of a data output.
    std::string output(const GraphNode& n, std::string_view pin, int depth) {
        if (depth > 64) {
            error(n.id, "data wires form a loop");
            return "nil";
        }
        const NodeDef* d = def(n);
        if (d == nullptr) {
            return "nil";
        }
        auto in = [&](std::string_view p) { return input(n, p, depth); };
        const std::string& t = n.type;
        if (t == "action.spawn" || t == "action.clone") return std::format("self.__n{}_entity", n.id);
        if (has_locals(t)) {
            if (!scope_.contains(n.id)) {
                error(n.id, std::format("'{}' of '{}' can only be used on the execution path that follows it", pin, d->title));
                return "nil";
            }
            return local_name(n, pin);
        }
        if (t == "data.get_variable") return variable_ref(n);
        if (t == "data.self") return "self.entity";
        if (t == "data.find_entity") return std::format("world.find({})", in("name"));
        if (t == "data.get_position") return std::format("({}):position()", in("target"));
        if (t == "data.get_world_position") return std::format("({}):world_position()", in("target"));
        if (t == "data.forward") return std::format("({}):forward()", in("target"));
        if (t == "data.delta_time") return "time.dt";
        if (t == "data.time") return "time.time";
        if (t == "input.key_down") return std::format("(input.available() and input.key_down({}))", in("key"));
        if (t == "input.axis") return std::format("(input.available() and input.axis({}, {}) or 0)", in("positive"), in("negative"));
        if (t == "input.mouse_captured") return "(input.available() and input.mouse_captured())";
        if (t == "input.mouse_delta") {
            if (pin != "x" && pin != "y") {
                error(n.id, std::format("unknown output '{}'", pin));
                return "0";
            }
            return std::format("(input.available() and input.mouse_delta().{} or 0)", pin);
        }
        if (t == "math.add") return std::format("({} + {})", in("a"), in("b"));
        if (t == "math.subtract") return std::format("({} - {})", in("a"), in("b"));
        if (t == "math.multiply") return std::format("({} * {})", in("a"), in("b"));
        if (t == "math.divide") return std::format("({} / {})", in("a"), in("b"));
        if (t == "math.sin") return std::format("math.sin({})", in("radians"));
        if (t == "math.cos") return std::format("math.cos({})", in("radians"));
        if (t == "math.abs") return std::format("math.abs({})", in("value"));
        if (t == "math.min") return std::format("math.min({}, {})", in("a"), in("b"));
        if (t == "math.max") return std::format("math.max({}, {})", in("a"), in("b"));
        if (t == "math.clamp") return std::format("math.max({}, math.min({}, {}))", in("min"), in("max"), in("value"));
        if (t == "math.lerp") {
            const std::string a = in("a");
            return std::format("({0} + ({1} - {0}) * {2})", a, in("b"), in("t"));
        }
        if (t == "math.random") {
            const std::string lo = in("min");
            return std::format("({0} + math.random() * ({1} - {0}))", lo, in("max"));
        }
        if (t == "compare.greater") return std::format("({} > {})", in("a"), in("b"));
        if (t == "compare.less") return std::format("({} < {})", in("a"), in("b"));
        if (t == "compare.equal") return std::format("({} == {})", in("a"), in("b"));
        if (t == "logic.and") return std::format("({} and {})", in("a"), in("b"));
        if (t == "logic.or") return std::format("({} or {})", in("a"), in("b"));
        if (t == "logic.not") return std::format("(not {})", in("a"));
        if (t == "vector.make") return std::format("Vec3({}, {}, {})", in("x"), in("y"), in("z"));
        if (t == "vector.break") {
            if (pin != "x" && pin != "y" && pin != "z") {
                error(n.id, std::format("unknown output '{}'", pin));
                return "0";
            }
            return std::format("({}).{}", in("vector"), pin);
        }
        if (t == "vector.add") return std::format("({} + {})", in("a"), in("b"));
        if (t == "vector.subtract") return std::format("({} - {})", in("a"), in("b"));
        if (t == "vector.scale") return std::format("({} * {})", in("vector"), in("scale"));
        if (t == "vector.length") return std::format("({}):length()", in("vector"));
        if (t == "vector.normalize") return std::format("({}):normalized()", in("vector"));
        if (t == "vector.distance") return std::format("({}):distance({})", in("a"), in("b"));
        if (t == "text.join") return std::format("(tostring({}) .. tostring({}))", in("a"), in("b"));
        if (t == "text.format_number") {
            const std::string value = in("value");
            return std::format("string.format(\"%.\" .. math.floor(math.max(0, math.min(9, {}))) .. \"f\", {})",
                               in("decimals"), value);
        }
        if (t == "math.modulo") return std::format("({} % {})", in("a"), in("b"));
        if (t == "math.power") return std::format("(({}) ^ ({}))", in("a"), in("b"));
        if (t == "math.round") return std::format("math.floor({} + 0.5)", in("value"));
        if (t == "math.floor") return std::format("math.floor({})", in("value"));
        if (t == "math.ceil") return std::format("math.ceil({})", in("value"));
        if (t == "math.select" || t == "vector.select") {
            // A function, not `c and a or b`: that idiom breaks when a is false or nil.
            const std::string c = in("condition");
            const std::string a = in("a");
            return std::format("(function() if {} then return {} end return {} end)()", c, a, in("b"));
        }
        if (t == "math.random_bool") return std::format("(math.random() < {})", in("chance"));
        if (t == "vector.lerp") {
            const std::string a = in("a");
            return std::format("({0} + ({1} - {0}) * {2})", a, in("b"), in("t"));
        }
        if (t == "vector.direction") {
            const std::string from = in("from");
            return std::format("(({}) - ({})):normalized()", in("to"), from);
        }
        if (t == "data.get_name") return std::format("({}):name()", in("target"));
        if (t == "data.get_tag") return std::format("({}):tag()", in("target"));
        if (t == "data.is_valid") {
            return std::format("(function(t) return t ~= nil and t:valid() end)({})", in("target"));
        }
        if (t == "data.get_velocity") {
            return std::format("(physics and physics.velocity({}) or Vec3(0, 0, 0))", in("target"));
        }
        if (t == "save.get") {
            const std::string key = in("key");
            return std::format("(function(k, d) if save then return save.get(k, d) end return d end)({}, {})", key,
                               value_input(n, "default", depth));
        }
        if (t == "save.has") return std::format("(save ~= nil and save.has({}))", in("key"));
        if (t == "game.name") return "(game and game.name() or \"\")";
        error(n.id, std::format("'{}' has no value output", d->title));
        return "nil";
    }

    std::string variable_ref(const GraphNode& n) {
        if (g_.find_variable(n.variable) == nullptr) {
            error(n.id, n.variable.empty() ? std::string("no variable selected")
                                           : std::format("variable '{}' does not exist", n.variable));
            return "nil";
        }
        return "self." + n.variable;
    }

    // Nodes whose data outputs are Lua locals, visible only on their own execution path.
    static bool has_locals(std::string_view type) {
        return type == "flow.for_loop" || type == "flow.for_each_child" || type == "action.raycast" ||
               type.starts_with("event.");
    }

    static std::string local_name(const GraphNode& n, std::string_view pin) {
        return std::format("__n{}_{}", n.id, pin);
    }

    // Debug builds: mark the exec wire leaving `pin` of `from` as it runs.
    void trace(std::string& out, const GraphNode& from, std::string_view pin, const std::string& ind) {
        const NodeDef* d = find_node_def(from.type);
        if (!options_.trace || d == nullptr) {
            return;
        }
        for (usize i = 0; i < d->outputs.size(); ++i) {
            if (d->outputs[i].name == pin) {
                out += std::format("{}__gt({})\n", ind, graph_trace_key(from.id, static_cast<u32>(i)));
            }
        }
    }

    // Emits the chain that starts at exec output `pin` of `from`.
    void chain(std::string& out, const GraphNode& from, std::string_view pin, const std::string& ind,
               std::vector<u32>& path) {
        const GraphNode* src = &from;
        const GraphLink* l = g_.output_link(from.id, pin);
        const GraphNode* n = nullptr;
        for (usize hops = 0; l != nullptr; ++hops) {
            n = g_.find(l->to_node);
            if (n == nullptr) {
                error(src->id, "an execution wire leads to a missing node");
                return;
            }
            trace(out, *src, l->from_pin, ind);
            if (n->type != kRerouteType) {
                break;
            }
            if (hops > g_.nodes.size()) {
                error(n->id, "execution loops back through reroutes");
                return;
            }
            src = n;
            l = g_.output_link(n->id, "out");
        }
        if (l == nullptr) {
            return;
        }
        const std::string& entry = l->to_pin;
        // 'reset' / 'open' / ... only change state and continue nowhere, so they cannot recurse.
        if (entry == "in" && std::find(path.begin(), path.end(), n->id) != path.end()) {
            error(n->id, std::format("execution loops back into '{}'", title(*n)));
            return;
        }
        if (path.size() > 100) {
            error(n->id, "execution chain too long");
            return;
        }
        const NodeDef* d = def(*n);
        if (d == nullptr) {
            return;
        }
        const PinDef* in_pin = find_pin(d->inputs, entry);
        if (in_pin == nullptr || in_pin->type != PinType::Exec) {
            error(n->id, std::format("'{}' cannot be executed", d->title));
            return;
        }
        path.push_back(n->id);
        statement(out, *n, entry, ind, path);
        path.pop_back();
    }

    // Entity action guarded against invalid / nil targets.
    void entity_call(std::string& out, const GraphNode& n, const std::string& ind, const std::string& call, int depth = 0) {
        out += std::format("{}do local t = {} if t and t:valid() then t:{} end end\n", ind, input(n, "target", depth), call);
    }

    // The options table of a UI node: placement, then `extra` fields.
    std::string ui_options(const GraphNode& n, const std::string& extra) {
        const std::string anchor = input(n, "anchor", 0);
        const std::string x = input(n, "x", 0);
        return std::format("{{ anchor = {}, x = {}, y = {}, {} }}", anchor, x, input(n, "y", 0), extra);
    }

    std::string ui_size_color(const GraphNode& n) {
        const std::string w = input(n, "width", 0);
        const std::string h = input(n, "height", 0);
        return std::format("size = {{ {}, {} }}, color = {}", w, h, input(n, "color", 0));
    }

    // Flow nodes with state or loops; false if `n` is not one of them.
    template <typename In, typename Then>
    bool flow_statement(std::string& out, const GraphNode& n, const std::string& entry, const std::string& ind, In&& in,
                        Then&& then) {
        const std::string& t = n.type;
        const std::string  i1 = ind + "    ";
        const std::string  i2 = i1 + "    ";
        if (t == "flow.for_loop") {
            const std::string first = in("first");
            const std::string last = in("last");
            out += std::format("{}for {} = math.floor({}), math.floor({}) do\n", ind, local_name(n, "index"), first, last);
            scope_.insert(n.id);
            then("body", i1);
            scope_.erase(n.id);
            out += ind + "end\n";
            then("done", ind);
        } else if (t == "flow.while") {
            const std::string count = local_name(n, "count");
            out += std::format("{}do local {} = 0\n", ind, count);
            out += std::format("{}while {} do\n", i1, in("condition"));
            out += std::format("{}{} = {} + 1\n", i2, count, count);
            out += std::format("{}if {} > 10000 then log.warn(\"visual script: While (node {}) stopped after 10000 rounds\") break end\n",
                               i2, count, n.id);
            then("body", i2);
            out += std::format("{}end\n{}end\n", i1, ind);
            then("done", ind);
        } else if (t == "flow.for_each_child") {
            out += std::format("{}do local t = {} if t and t:valid() then\n", ind, in("target"));
            out += std::format("{}for {}, {} in ipairs(t:children()) do\n", i1, local_name(n, "index"), local_name(n, "child"));
            scope_.insert(n.id);
            then("body", i2);
            scope_.erase(n.id);
            out += std::format("{}end\n{}end end\n", i1, ind);
            then("done", ind);
        } else if (t == "flow.do_once") {
            const std::string done = std::format("self.__n{}_done", n.id);
            if (entry == "reset") {
                out += std::format("{}{} = false\n", ind, done);
            } else {
                out += std::format("{}if not {} then\n{}{} = true\n", ind, done, i1, done);
                then("then", i1);
                out += ind + "end\n";
            }
        } else if (t == "flow.gate") {
            const std::string state = std::format("self.__n{}_open", n.id);
            // nil = never touched: still in its start state.
            const std::string is_open = std::format("({0} == true or ({0} == nil and {1}))", state, in("start_open"));
            if (entry == "open" || entry == "close") {
                out += std::format("{}{} = {}\n", ind, state, entry == "open");
            } else if (entry == "toggle") {
                out += std::format("{}{} = not {}\n", ind, state, is_open);
            } else {
                out += std::format("{}if {} then\n", ind, is_open);
                then("then", i1);
                out += ind + "end\n";
            }
        } else if (t == "flow.flip_flop") {
            const std::string state = std::format("self.__n{}_b", n.id);
            out += std::format("{0}{1} = not {1}\n{0}if {1} then\n", ind, state);
            then("a", i1);
            out += ind + "else\n";
            then("b", i1);
            out += ind + "end\n";
        } else if (t == "flow.retrigger_delay") {
            const std::string handle = std::format("self.__n{}_timer", n.id);
            out += std::format("{}if {} then timer.cancel({}) end\n", ind, handle, handle);
            out += std::format("{}{} = timer.after({}, function()\n", ind, handle, in("seconds"));
            then("then", i1);
            out += ind + "end)\n";
        } else if (t == "flow.cooldown") {
            const std::string next = std::format("self.__n{}_next", n.id);
            out += std::format("{0}if time.time >= ({1} or 0.0) then\n{2}{1} = time.time + {3}\n", ind, next, i1,
                               in("seconds"));
            then("then", i1);
            out += ind + "else\n";
            then("blocked", i1);
            out += ind + "end\n";
        } else {
            return false;
        }
        return true;
    }

    void statement(std::string& out, const GraphNode& n, const std::string& entry, const std::string& ind,
                   std::vector<u32>& path) {
        const std::string& t = n.type;
        auto in = [&](std::string_view p) { return input(n, p, 0); };
        auto then = [&](std::string_view p, const std::string& i) {
            std::vector<u32> sub = path;
            chain(out, n, p, i, sub);
        };
        if (flow_statement(out, n, entry, ind, in, then)) {
            return;
        }
        if (t == "action.raycast") {
            const std::string i1 = ind + "    ";
            const std::string origin = in("origin");
            const std::string dir = in("direction");
            const std::string dist = in("distance");
            out += std::format("{}do local __hit if physics then __hit = physics.raycast({}, {}, {}, {}) end\n", ind,
                               origin, dir, dist, in("ignore"));
            for (const char* p : { "entity", "point", "normal", "distance" }) {
                out += std::format("{}local {} = __hit and __hit.{}\n", i1, local_name(n, p), p);
            }
            out += i1 + "if __hit then\n";
            scope_.insert(n.id);
            then("hit", i1 + "    ");
            out += i1 + "else\n";
            then("miss", i1 + "    ");
            scope_.erase(n.id);
            out += std::format("{}end\n{}end\n", i1, ind);
            return;
        }
        if (t == "flow.branch") {
            out += std::format("{}if {} then\n", ind, in("condition"));
            then("true", ind + "    ");
            out += ind + "else\n";
            then("false", ind + "    ");
            out += ind + "end\n";
            return;
        }
        if (t == "flow.sequence") {
            for (const char* p : { "then 1", "then 2", "then 3" }) {
                then(p, ind);
            }
            return;
        }
        if (t == "flow.delay") {
            out += std::format("{}timer.after({}, function()\n", ind, in("seconds"));
            then("then", ind + "    ");
            out += ind + "end)\n";
            return;
        }
        if (t == "ui.button") {
            const std::string label = in("label");
            const std::string extra = std::format("{}, font_size = {}", ui_size_color(n), in("font_size"));
            out += std::format("{}if ui and ui.button(tostring({}), {}) then\n", ind, label, ui_options(n, extra));
            then("clicked", ind + "    ");
            out += ind + "end\n";
            then("then", ind);
            return;
        }
        if (t == "save.read") {
            out += std::format("{}if save and save.read({}) then\n", ind, in("slot"));
            then("success", ind + "    ");
            out += ind + "else\n";
            then("failed", ind + "    ");
            out += ind + "end\n";
            return;
        }
        if (t == "action.move_over_time" || t == "action.move_to_over_time" || t == "action.rotate_over_time") {
            // A per-update timer interpolates with smoothstep easing; 'finished' runs inside it at k = 1.
            const std::string i2 = ind + "    ";
            const std::string i3 = i2 + "    ";
            const std::string i4 = i3 + "    ";
            out += std::format("{}do local t = {} if t and t:valid() then\n", ind, in("target"));
            out += std::format("{}local dur, ease, t0 = math.max({}, 0.001), {}, time.time\n", i2, in("seconds"), in("ease"));
            if (t == "action.rotate_over_time") {
                out += std::format("{}local axis, total, done = ({}):normalized(), {}, 0.0\n", i2, in("axis"), in("degrees"));
            } else if (t == "action.move_over_time") {
                // Additive: each tick applies only its share of the offset, so overlapping moves (a
                // hop pressed again mid-air) add up and a matching opposite move always lands back.
                out += std::format("{}local delta, done = {}, 0.0\n", i2, in("offset"));
            } else {
                out += std::format("{}local from = t:position()\n{}local delta = {} - from\n", i2, i2, in("position"));
            }
            out += std::format("{}timer.every(0.0001, function(h)\n", i2);
            out += std::format("{}local k = math.min((time.time - t0) / dur, 1.0)\n", i3);
            out += std::format("{}local s = ease and k * k * (3.0 - 2.0 * k) or k\n", i3);
            if (t == "action.rotate_over_time") {
                out += std::format("{}if t:valid() then t:rotate(Quat.angle_axis(math.rad(total * s - done), axis)) end\n", i3);
                out += std::format("{}done = total * s\n", i3);
            } else if (t == "action.move_over_time") {
                out += std::format("{}if t:valid() then t:set_position(t:position() + delta * (s - done)) end\n", i3);
                out += std::format("{}done = s\n", i3);
            } else {
                out += std::format("{}if t:valid() then t:set_position(from + delta * s) end\n", i3);
            }
            out += std::format("{}if k >= 1.0 then\n{}h:cancel()\n", i3, i4);
            then("finished", i4);
            out += std::format("{}end\n{}end)\n{}end end\n", i3, i2, ind);
        } else if (t == "action.print") {
            out += std::format("{}log.info(tostring({}))\n", ind, in("value"));
        } else if (t == "action.set_position") {
            entity_call(out, n, ind, std::format("set_position({})", in("position")));
        } else if (t == "action.set_world_position") {
            entity_call(out, n, ind, std::format("set_world_position({})", in("position")));
        } else if (t == "action.translate") {
            entity_call(out, n, ind, std::format("translate({})", in("offset")));
        } else if (t == "action.rotate") {
            entity_call(out, n, ind, std::format("rotate(Quat.angle_axis(math.rad({}), ({}):normalized()))", in("degrees"), in("axis")));
        } else if (t == "action.set_scale") {
            entity_call(out, n, ind, std::format("set_scale({})", in("scale")));
        } else if (t == "action.set_visible") {
            entity_call(out, n, ind, std::format("set_visible({})", in("visible")));
        } else if (t == "action.look_at") {
            entity_call(out, n, ind, std::format("look_at({})", in("position")));
        } else if (t == "action.destroy") {
            entity_call(out, n, ind, "destroy()");
        } else if (t == "action.spawn") {
            out += std::format("{}self.__n{}_entity = world.spawn({})\n", ind, n.id, in("name"));
            out += std::format("{}self.__n{}_entity:set_position({})\n", ind, n.id, in("position"));
        } else if (t == "action.emit_event") {
            // Unwired and empty = no payload (also every graph saved before payloads existed).
            const auto it = n.values.find("payload");
            const bool typed = it != n.values.end() && std::holds_alternative<std::string>(it->second) &&
                               !std::get<std::string>(it->second).empty();
            const std::string name = in("name");
            const std::string payload =
                g_.data_source(n.id, "payload") != nullptr || typed ? std::format("{{ value = {} }}", in("payload")) : "{}";
            out += std::format("{}events.emit({}, {})\n", ind, name, payload);
        } else if (t == "action.set_light_color" || t == "action.set_light_intensity") {
            const bool color = t == "action.set_light_color";
            out += std::format("{}do local t = {} local l = t and t:valid() and t:light() if l then l.{} = {} end end\n",
                               ind, in("target"), color ? "color" : "intensity", in(color ? "color" : "intensity"));
        } else if (t == "action.set_name") {
            entity_call(out, n, ind, std::format("set_name(tostring({}))", in("name")));
        } else if (t == "action.set_tag") {
            entity_call(out, n, ind, std::format("set_tag(math.floor(math.max(0, {})))", in("tag")));
        } else if (t == "action.clone") {
            const std::string source = in("source");
            const std::string self_entity = std::format("self.__n{}_entity", n.id);
            out += std::format("{}do local t = {} {} = t and t:valid() and world.clone(t) or nil end\n", ind, source, self_entity);
            out += std::format("{}if {} then {}:set_position({}) end\n", ind, self_entity, self_entity, in("position"));
        } else if (t == "action.apply_impulse" || t == "action.set_velocity") {
            const bool impulse = t == "action.apply_impulse";
            out += std::format("{}do local t = {} if physics and t and t:valid() then physics.{}(t, {}) end end\n", ind,
                               in("target"), impulse ? "add_impulse" : "set_velocity", in(impulse ? "impulse" : "velocity"));
        } else if (t == "action.burst_particles" || t == "action.play_particles" || t == "action.stop_particles") {
            const std::string call = t == "action.burst_particles" ? std::format("burst({})", in("count"))
                                     : t == "action.play_particles" ? std::string("play()")
                                                                    : std::string("stop()");
            out += std::format("{}do local t = {} local p = t and t:valid() and t:particles() if p then p:{} end end\n",
                               ind, in("target"), call);
        } else if (t == "action.play_sound") {
            const std::string file = in("path");
            out += std::format("{}if audio then audio.play({}, {{ volume = {} }}) end\n", ind, file, in("volume"));
        } else if (t == "ui.text") {
            const std::string text = in("text");
            const std::string extra = std::format("size = {}, color = {}", in("size"), in("color"));
            out += std::format("{}if ui then ui.text(tostring({}), {}) end\n", ind, text, ui_options(n, extra));
        } else if (t == "ui.bar") {
            const std::string value = in("value");
            out += std::format("{}if ui then ui.bar({}, {}) end\n", ind, value, ui_options(n, ui_size_color(n)));
        } else if (t == "ui.panel") {
            const std::string w = in("width");
            const std::string h = in("height");
            const std::string color = in("color");
            const std::string extra = std::format(
                "size = {{ {}, {} }}, color = (function(c, a) return {{ c.x, c.y, c.z, a }} end)({}, {})", w, h, color,
                in("opacity"));
            out += std::format("{}if ui then ui.panel({}) end\n", ind, ui_options(n, extra));
        } else if (t == "ui.image") {
            const std::string file = in("path");
            out += std::format("{}if ui then ui.image({}, {}) end\n", ind, file, ui_options(n, ui_size_color(n)));
        } else if (t == "save.set") {
            const std::string key = in("key");
            out += std::format("{}if save then save.set({}, {}) end\n", ind, key, value_input(n, "value", 0));
        } else if (t == "save.write") {
            out += std::format("{}if save then save.write({}) end\n", ind, in("slot"));
        } else if (t == "input.capture_mouse") {
            const std::string captured = in("captured");
            out += std::format("{}input.set_mouse_captured({} and true or false)\n", ind, captured);
        } else if (t == "game.restart" || t == "game.quit") {
            out += std::format("{}if game then {}() end\n", ind, t);
        } else if (t == "game.load_scene") {
            out += std::format("{}if game then game.load_scene({}) end\n", ind, in("path"));
        } else if (t == "game.time_scale") {
            out += std::format("{}if game then game.time_scale({}) end\n", ind, in("scale"));
        } else if (t == "action.set_variable") {
            const std::string ref = variable_ref(n);
            if (ref != "nil") {
                out += std::format("{}{} = {}\n", ind, ref, in("value"));
            }
        } else {
            error(n.id, std::format("'{}' cannot be executed", title(n)));
            return;
        }
        then("then", ind);
    }

    bool used_data(const GraphNode& n, std::string_view pin) const {
        return std::any_of(g_.links.begin(), g_.links.end(),
                           [&](const GraphLink& l) { return l.from_node == n.id && l.from_pin == pin; });
    }

    std::string run(std::string_view source_name) {
        // Structural checks.
        std::set<u32> ids;
        for (const GraphNode& n : g_.nodes) {
            if (!ids.insert(n.id).second || n.id == 0) {
                error(n.id, "duplicate or zero node id");
            }
            const NodeDef* d = def(n);
            if (d != nullptr && d->uses_variable) {
                (void)variable_ref(n);
            }
        }
        for (const GraphLink& l : g_.links) {
            const GraphNode* a = g_.find(l.from_node);
            const GraphNode* b = g_.find(l.to_node);
            if (a == nullptr || b == nullptr) {
                error(0, "a wire connects a missing node");
                continue;
            }
            const NodeDef* da = find_node_def(a->type);
            const NodeDef* db = find_node_def(b->type);
            if (da == nullptr || db == nullptr) {
                continue;
            }
            if (find_pin(da->outputs, l.from_pin) == nullptr || find_pin(db->inputs, l.to_pin) == nullptr) {
                error(b->id, std::format("wire to unknown pin '{}' / '{}'", l.from_pin, l.to_pin));
                continue;
            }
            const bool untyped = (a->type == kRerouteType && g_.pin_type(*a, l.from_pin, true) == PinType::Any) ||
                                 (b->type == kRerouteType && g_.pin_type(*b, l.to_pin, false) == PinType::Any);
            if (!untyped && !pins_compatible(g_.pin_type(*a, l.from_pin, true), g_.pin_type(*b, l.to_pin, false))) {
                error(b->id, std::format("'{}' cannot take a {} value", l.to_pin, pin_type_name(g_.pin_type(*a, l.from_pin, true))));
            }
        }
        std::set<std::string> var_names;
        for (const GraphVariable& v : g_.variables) {
            if (!valid_identifier(v.name) || v.name.starts_with("__") || v.name == "entity") {
                error(0, std::format("invalid variable name '{}'", v.name));
            } else if (!var_names.insert(v.name).second) {
                error(0, std::format("duplicate variable '{}'", v.name));
            }
        }

        std::string start, update, keys, fixed, destroy;
        const std::string ind = "    ";
        std::vector<const GraphNode*> events;
        for (const GraphNode& n : g_.nodes) {
            if (n.type.starts_with("event.")) {
                events.push_back(&n);
            }
        }
        std::sort(events.begin(), events.end(), [](const GraphNode* a, const GraphNode* b) { return a->id < b->id; });
        auto used = [&](const GraphNode& n, std::string_view pin) { return g_.output_link(n.id, pin) != nullptr; };
        for (const GraphNode* e : events) {
            std::vector<u32> path{ e->id };
            auto in = [&](std::string_view p) { return input(*e, p, 0); };
            scope_ = { e->id };
            if (e->type == "event.start") {
                chain(start, *e, "then", ind, path);
            } else if (e->type == "event.update") {
                chain(update, *e, "then", ind, path);
            } else if (e->type == "event.fixed_update") {
                chain(fixed, *e, "then", ind, path);
            } else if (e->type == "event.destroy") {
                chain(destroy, *e, "then", ind, path);
            } else if (e->type == "event.key_pressed" || e->type == "event.key_released" ||
                       e->type == "event.mouse_pressed") {
                const bool mouse = e->type == "event.mouse_pressed";
                keys += std::format("{}if input.{}({}) then\n", ind + ind,
                                    mouse                             ? "mouse_pressed"
                                    : e->type == "event.key_pressed" ? "key_pressed"
                                                                     : "key_released",
                                    in(mouse ? "button" : "key"));
                chain(keys, *e, "then", ind + ind + ind, path);
                keys += ind + ind + "end\n";
            } else if (e->type == "event.custom") {
                const std::string name = in("name");
                if (used(*e, "value")) {
                    start += std::format("{}events.subscribe({}, function(__p)\n", ind, name);
                    start += std::format("{}local {} = __p and __p.value\n", ind + ind, local_name(*e, "value"));
                } else {
                    start += std::format("{}events.subscribe({}, function()\n", ind, name);
                }
                chain(start, *e, "then", ind + ind, path);
                start += ind + "end)\n";
            } else if (e->type == "event.timer") {
                start += std::format("{}timer.every({}, function()\n", ind, in("seconds"));
                chain(start, *e, "then", ind + ind, path);
                start += ind + "end)\n";
            } else if (e->type.starts_with("event.collision_") || e->type.starts_with("event.trigger_")) {
                // Gameplay forwards physics contacts as "physics.contact_begin" / "_end" { a, b, ... }.
                const bool begin = e->type == "event.collision_begin" || e->type == "event.trigger_enter";
                const bool trigger = e->type.starts_with("event.trigger_");
                const std::string other = local_name(*e, "other");
                start += std::format("{}events.subscribe(\"physics.contact_{}\", function(__p)\n", ind, begin ? "begin" : "end");
                start += std::format("{}if __p.trigger ~= {} then return end\n", ind + ind, trigger);
                start += std::format("{}local {}\n", ind + ind, other);
                start += std::format("{}if __p.a == self.entity then {} = __p.b elseif __p.b == self.entity then {} = __p.a else return end\n",
                                     ind + ind, other, other);
                if (used_data(*e, "point")) {
                    start += std::format("{}local {} = __p.point\n", ind + ind, local_name(*e, "point"));
                }
                if (used_data(*e, "speed")) {
                    start += std::format("{}local {} = __p.speed\n", ind + ind, local_name(*e, "speed"));
                }
                chain(start, *e, "then", ind + ind, path);
                start += ind + "end)\n";
            } else {
                def(*e);
            }
        }
        scope_.clear();
        if (!keys.empty()) {
            update += ind + "if input.available() then\n" + keys + ind + "end\n";
        }

        std::string lua = std::format("-- Generated by the Aether visual script compiler from {}.\n"
                                      "-- Edit the graph in the editor, not this code.\n",
                                      source_name.empty() ? std::string_view("a graph") : source_name);
        lua += "properties = {\n";
        for (const GraphVariable& v : g_.variables) {
            if (valid_identifier(v.name)) {
                lua += std::format("    {} = {},\n", v.name, typed_literal(v.value, v.type));
            }
        }
        lua += "}\n\n";
        lua += "function on_start(self)\n" + start + "end\n\n";
        lua += "function on_update(self, dt)\n" + update + "end\n";
        if (!fixed.empty()) {
            lua += "\nfunction on_fixed_update(self, dt)\n" + fixed + "end\n";
        }
        if (!destroy.empty()) {
            lua += "\nfunction on_destroy(self)\n" + destroy + "end\n";
        }
        return lua;
    }

private:
    const VisualGraph&         g_;
    GraphCompileResult&        r_;
    const GraphCompileOptions& options_;
    std::set<u32>              scope_; // nodes whose local outputs are visible here
};
} // namespace

GraphCompileResult compile_graph_to_lua(const VisualGraph& graph, std::string_view source_name,
                                        const GraphCompileOptions& options) {
    GraphCompileResult r;
    Compiler           c(graph, r, options);
    r.lua = c.run(source_name);
    return r;
}

} // namespace aether::scripting
