// test_visual_script.cpp — visual scripts (ADR-0018): graph editing rules, JSON round trip,
// compiler errors, and compiled graphs running in a ScriptVM (events, flow, variables as
// properties, input, timers, custom events, hot reload).
#include "script_test_utils.h"

#include "aether/core/input.h"
#include "aether/core/paths.h"
#include "aether/scene/components.h"
#include "aether/scene/hierarchy_utils.h"
#include "aether/scene/transform_utils.h"
#include "aether/scripting/lua_integration.h"
#include "aether/scripting/visual_script.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <filesystem>
#include <string>

using namespace aether;
using namespace aether::scripting;
using aether::scripting::test::ScriptFixture;

namespace {
bool has_error(const GraphCompileResult& r, std::string_view text) {
    for (const GraphError& e : r.errors) {
        if (e.message.find(text) != std::string::npos) {
            return true;
        }
    }
    return false;
}
} // namespace

TEST_CASE("visual script: node library and connection rules") {
    CHECK(node_library().size() > 50);
    for (const NodeDef& d : node_library()) {
        CHECK(find_node_def(d.type) == &d); // unique ids
    }
    CHECK(find_node_def("nope") == nullptr);

    VisualGraph g;
    const u32   start = g.add_node("event.start");
    const u32   print = g.add_node("action.print");
    const u32   add = g.add_node("math.add");
    const u32   pos = g.add_node("data.get_position");
    CHECK(g.add_node("unknown.node") == 0);
    CHECK(std::get<f64>(g.find(add)->values.at("a")) == 0.0);

    CHECK(g.connect(start, "then", print, "in"));
    CHECK_FALSE(g.connect(start, "then", add, "a"));       // exec -> number
    CHECK_FALSE(g.connect(pos, "position", add, "a"));     // vector -> number
    CHECK(g.connect(pos, "position", print, "value"));     // anything -> Any
    CHECK(g.connect(add, "result", print, "value"));       // replaces the previous data wire
    CHECK(g.input_link(print, "value")->from_node == add);
    CHECK_FALSE(g.connect(add, "result", add, "a"));       // no self links
    CHECK_FALSE(g.connect(start, "missing", print, "in")); // unknown pin
    const u32 print2 = g.add_node("action.print");
    CHECK(g.connect(start, "then", print2, "in")); // an exec output drives one node
    CHECK(g.output_link(start, "then")->to_node == print2);
    CHECK(g.links.size() == 2);

    g.remove_node(add);
    CHECK(g.find(add) == nullptr);
    CHECK(g.input_link(print, "value") == nullptr);

    // Variables type Get / Set Variable pins.
    g.variables.push_back(GraphVariable{ "speed", PinType::Number, 2.0 });
    const u32 get = g.add_node("data.get_variable");
    CHECK(g.find(get)->variable == "speed");
    CHECK(g.pin_type(*g.find(get), "value", true) == PinType::Number);
    const u32 mul = g.add_node("math.multiply");
    CHECK(g.connect(get, "value", mul, "a"));
}

TEST_CASE("visual script: JSON round trip") {
    VisualGraph g = make_starter_graph();
    g.variables.push_back(GraphVariable{ "label", PinType::String, std::string("hi \"there\"") });
    g.variables.push_back(GraphVariable{ "dir", PinType::Vector, Vec3(1, 2, 3) });
    g.variables.push_back(GraphVariable{ "on", PinType::Bool, true });
    const u32 set = g.add_node("action.set_variable", Vec2(5.0f, 6.0f));
    g.find(set)->variable = "dir";
    const std::string text = graph_to_json(g);
    auto              back = graph_from_json(text);
    REQUIRE(back);
    CHECK(graph_to_json(*back) == text);
    CHECK(back->nodes.size() == g.nodes.size());
    CHECK(back->links.size() == g.links.size());
    CHECK(std::get<Vec3>(back->variables[1].value) == Vec3(1, 2, 3));
    CHECK(back->find(set)->variable == "dir");
    CHECK(back->find(set)->position == Vec2(5.0f, 6.0f));

    CHECK_FALSE(graph_from_json("not json"));
    CHECK_FALSE(graph_from_json(R"({"format":"aether.scene","version":1})"));
    CHECK_FALSE(graph_from_json(R"({"format":"aether.graph","version":2})"));
    CHECK_FALSE(graph_from_json(R"({"format":"aether.graph","version":1,"nodes":[{"type":"event.start"}]})"));
}

TEST_CASE("visual script: compiler errors") {
    VisualGraph g;
    const u32   start = g.add_node("event.start");
    const u32   a = g.add_node("action.print");
    const u32   b = g.add_node("action.print");
    g.connect(start, "then", a, "in");
    g.connect(a, "then", b, "in");
    g.links.push_back(GraphLink{ b, "then", a, "in" }); // a -> b -> a
    CHECK(has_error(compile_graph_to_lua(g), "loops back"));

    VisualGraph d;
    const u32   m1 = d.add_node("math.add");
    const u32   m2 = d.add_node("math.add");
    const u32   s = d.add_node("event.start");
    const u32   p = d.add_node("action.print");
    d.connect(s, "then", p, "in");
    d.connect(m1, "result", p, "value");
    d.links.push_back(GraphLink{ m2, "result", m1, "a" });
    d.links.push_back(GraphLink{ m1, "result", m2, "a" });
    CHECK(has_error(compile_graph_to_lua(d), "loop"));

    VisualGraph v;
    const u32   get = v.add_node("data.get_variable");
    (void)get;
    CHECK(has_error(compile_graph_to_lua(v), "no variable selected"));
    v.variables.push_back(GraphVariable{ "2bad", PinType::Number, 0.0 });
    CHECK(has_error(compile_graph_to_lua(v), "invalid variable name"));

    VisualGraph u;
    GraphNode   n;
    n.id = 1;
    n.type = "action.teleport";
    u.nodes.push_back(n);
    CHECK(has_error(compile_graph_to_lua(u), "unknown node type"));

    VisualGraph t; // a hand-edited wire with incompatible types
    const u32   pos = t.add_node("data.get_position");
    const u32   add = t.add_node("math.add");
    t.links.push_back(GraphLink{ pos, "position", add, "a" });
    CHECK(has_error(compile_graph_to_lua(t), "cannot take a vector"));

    CHECK(compile_graph_to_lua(make_starter_graph()).ok());
}

TEST_CASE("visual script: a compiled graph runs like a Lua script") {
    ScriptFixture f;
    // On Start: position = (0, 0, 0); On Update: Move By (speed x dt) along +X; Print once > 1 m.
    VisualGraph g;
    g.variables.push_back(GraphVariable{ "speed", PinType::Number, 2.0 });
    g.variables.push_back(GraphVariable{ "announced", PinType::Bool, false });
    const u32 start = g.add_node("event.start");
    const u32 setp = g.add_node("action.set_position");
    g.connect(start, "then", setp, "in");
    const u32 update = g.add_node("event.update");
    const u32 move = g.add_node("action.translate");
    g.connect(update, "then", move, "in");
    const u32 speed = g.add_node("data.get_variable");
    g.find(speed)->variable = "speed";
    const u32 dt = g.add_node("data.delta_time");
    const u32 mul = g.add_node("math.multiply");
    g.connect(speed, "value", mul, "a");
    g.connect(dt, "seconds", mul, "b");
    const u32 vec = g.add_node("vector.make");
    g.connect(mul, "result", vec, "x");
    g.connect(vec, "vector", move, "offset");
    // Branch: x > 1 and not announced -> set announced, emit "arrived".
    const u32 branch = g.add_node("flow.branch");
    g.connect(move, "then", branch, "in");
    const u32 pos = g.add_node("data.get_position");
    const u32 brk = g.add_node("vector.break");
    g.connect(pos, "position", brk, "vector");
    const u32 gt = g.add_node("compare.greater");
    g.connect(brk, "x", gt, "a");
    g.find(gt)->values["b"] = 1.0;
    const u32 announced = g.add_node("data.get_variable");
    g.find(announced)->variable = "announced";
    const u32 notn = g.add_node("logic.not");
    g.connect(announced, "value", notn, "a");
    const u32 andn = g.add_node("logic.and");
    g.connect(gt, "result", andn, "a");
    g.connect(notn, "result", andn, "b");
    g.connect(andn, "result", branch, "condition");
    const u32 seta = g.add_node("action.set_variable");
    g.find(seta)->variable = "announced";
    g.find(seta)->values["value"] = true;
    g.connect(branch, "true", seta, "in");
    const u32 emit = g.add_node("action.emit_event");
    g.find(emit)->values["name"] = std::string("arrived");
    g.connect(seta, "then", emit, "in");
    // Another entity reacts to the event.
    const GraphCompileResult compiled = compile_graph_to_lua(g, "mover.aegraph");
    INFO(compiled.lua);
    REQUIRE(compiled.ok());
    f.write("mover.aegraph", graph_to_json(g));

    VisualGraph listener;
    listener.variables.push_back(GraphVariable{ "heard", PinType::Number, 0.0 });
    const u32 on_event = listener.add_node("event.custom");
    listener.find(on_event)->values["name"] = std::string("arrived");
    const u32 inc = listener.add_node("action.set_variable");
    listener.find(inc)->variable = "heard";
    const u32 get = listener.add_node("data.get_variable");
    listener.find(get)->variable = "heard";
    const u32 plus = listener.add_node("math.add");
    listener.find(plus)->values["b"] = 1.0;
    listener.connect(get, "value", plus, "a");
    listener.connect(plus, "result", inc, "value");
    listener.connect(on_event, "then", inc, "in");
    f.write("listener.aegraph", graph_to_json(listener));

    ScriptVM& vm = f.start();
    auto      declared = vm.declared_properties("mover.aegraph");
    REQUIRE(declared);
    CHECK(declared->size() == 2); // the graph variables are the script's properties

    const Entity mover = f.world.create("Mover");
    ScriptComponent c;
    c.script = "mover.aegraph";
    c.set_property("speed", 4.0); // inspector override of a graph variable
    f.world.add<ScriptComponent>(mover, c);
    const Entity ear = f.spawn("listener.aegraph", "Ear");
    scene::set_local_position(f.world, mover, Vec3(5, 5, 5)); // On Start resets it

    vm.update(0.1f); // start + first update: x = 0.4
    CHECK(vm.error_count() == 0);
    CHECK(f.world.get<TransformComponent>(mover).local.position.x == doctest::Approx(0.4f));
    CHECK(f.world.get<TransformComponent>(mover).local.position.y == doctest::Approx(0.0f));
    for (int i = 0; i < 5; ++i) {
        vm.update(0.1f); // x = 2.4 after 6 updates
    }
    CHECK(f.world.get<TransformComponent>(mover).local.position.x == doctest::Approx(2.4f));
    CHECK(std::get<bool>(*vm.get_field(mover, "announced")));
    CHECK(std::get<f64>(*vm.get_field(ear, "heard")) == doctest::Approx(1.0)); // emitted once
    CHECK(vm.error_count() == 0);
}

TEST_CASE("visual script: input, sequence, delay, timers, spawn and hot reload") {
    ScriptFixture f;
    VisualGraph   g;
    g.variables.push_back(GraphVariable{ "count", PinType::Number, 0.0 });
    g.variables.push_back(GraphVariable{ "ticks", PinType::Number, 0.0 });
    auto increment = [&](const char* var, f64 by) {
        const u32 set = g.add_node("action.set_variable");
        g.find(set)->variable = var;
        const u32 get = g.add_node("data.get_variable");
        g.find(get)->variable = var;
        const u32 add = g.add_node("math.add");
        g.find(add)->values["b"] = by;
        g.connect(get, "value", add, "a");
        g.connect(add, "result", set, "value");
        return set;
    };
    // Space: Sequence -> count += 1, then Delay 0.5 -> count += 10 and spawn "Pop".
    const u32 key = g.add_node("event.key_pressed");
    const u32 seq = g.add_node("flow.sequence");
    g.connect(key, "then", seq, "in");
    g.connect(seq, "then 1", increment("count", 1.0), "in");
    const u32 delay = g.add_node("flow.delay");
    g.find(delay)->values["seconds"] = 0.5;
    g.connect(seq, "then 2", delay, "in");
    const u32 add10 = increment("count", 10.0);
    g.connect(delay, "then", add10, "in");
    const u32 spawn = g.add_node("action.spawn");
    g.find(spawn)->values["name"] = std::string("Pop");
    g.connect(add10, "then", spawn, "in");
    // Every 0.25 s: ticks += 1.
    const u32 timer = g.add_node("event.timer");
    g.find(timer)->values["seconds"] = 0.25;
    g.connect(timer, "then", increment("ticks", 1.0), "in");
    REQUIRE(compile_graph_to_lua(g).ok());
    f.write("keys.aegraph", graph_to_json(g));

    ScriptVM&    vm = f.start();
    const Entity e = f.spawn("keys.aegraph");
    InputState   in{};
    vm.set_input(&in);
    vm.update(0.1f);
    CHECK(std::get<f64>(*vm.get_field(e, "count")) == 0.0);
    in.keys[static_cast<usize>(Key::Space)] = ButtonState::Pressed;
    vm.update(0.1f);
    in.keys[static_cast<usize>(Key::Space)] = ButtonState::Held;
    CHECK(std::get<f64>(*vm.get_field(e, "count")) == 1.0);
    for (int i = 0; i < 6; ++i) {
        vm.update(0.1f);
    }
    CHECK(std::get<f64>(*vm.get_field(e, "count")) == 11.0);
    CHECK((scene::find_by_name(f.world, "Pop") != kNullEntity));
    CHECK(std::get<f64>(*vm.get_field(e, "ticks")) >= 2.0);
    CHECK(vm.error_count() == 0);

    // A broken edit keeps the previous version; a fixed one reloads (graphs are just scripts).
    f.write("keys.aegraph", "{ broken");
    CHECK(vm.reload_changed() == 0);
    CHECK(vm.instance_state(e) == ScriptInstanceState::Running);
    VisualGraph g2 = g;
    g2.variables[0].value = 100.0;
    f.write("keys.aegraph", graph_to_json(g2));
    CHECK(vm.reload_changed() == 1);
    vm.set_input(nullptr);
}

TEST_CASE("visual script: smooth motion nodes interpolate and then run 'finished'") {
    ScriptFixture f;
    VisualGraph   g;
    g.variables.push_back(GraphVariable{ "done", PinType::Number, 0.0 });
    const u32 start = g.add_node("event.start");
    const u32 move = g.add_node("action.move_over_time");
    g.find(move)->values["offset"] = Vec3(0.0f, 2.0f, 0.0f);
    g.find(move)->values["seconds"] = 1.0;
    g.find(move)->values["ease"] = false; // linear, to check the halfway point
    g.connect(start, "then", move, "in");
    const u32 spin = g.add_node("action.rotate_over_time");
    g.find(spin)->values["degrees"] = 90.0;
    g.find(spin)->values["seconds"] = 0.5;
    g.connect(move, "then", spin, "in"); // 'then' continues immediately: both run together
    const u32 set = g.add_node("action.set_variable");
    g.find(set)->variable = "done";
    g.find(set)->values["value"] = 1.0;
    g.connect(move, "finished", set, "in");
    const GraphCompileResult c = compile_graph_to_lua(g);
    INFO(c.lua);
    REQUIRE(c.ok());
    f.write("tween.aegraph", graph_to_json(g));

    ScriptVM&    vm = f.start();
    const Entity e = f.spawn("tween.aegraph");
    vm.update(0.0f); // on_start: timers created at t0
    for (int i = 0; i < 5; ++i) {
        vm.update(0.1f);
    }
    const Transform& t = f.world.get<TransformComponent>(e).local;
    CHECK(t.position.y == doctest::Approx(1.0f).epsilon(0.02)); // halfway, linear
    CHECK(std::get<f64>(*vm.get_field(e, "done")) == 0.0);
    for (int i = 0; i < 8; ++i) {
        vm.update(0.1f);
    }
    CHECK(f.world.get<TransformComponent>(e).local.position.y == doctest::Approx(2.0f));
    CHECK(std::get<f64>(*vm.get_field(e, "done")) == 1.0); // 'finished' ran once
    // 90 degrees around +Y in total.
    const Vec3 fwd = f.world.get<TransformComponent>(e).local.rotation * Vec3(0.0f, 0.0f, -1.0f);
    CHECK(fwd.x == doctest::Approx(-1.0f).epsilon(0.01));
    CHECK(vm.error_count() == 0);
}

TEST_CASE("visual script: overlapping Move By Over Time hops always land back (additive moves)") {
    ScriptFixture f;
    VisualGraph   g;
    const u32     key = g.add_node("event.key_pressed");
    const u32     up = g.add_node("action.move_over_time");
    g.find(up)->values["offset"] = Vec3(0.0f, 1.0f, 0.0f);
    g.find(up)->values["seconds"] = 0.3;
    const u32 down = g.add_node("action.move_over_time");
    g.find(down)->values["offset"] = Vec3(0.0f, -1.0f, 0.0f);
    g.find(down)->values["seconds"] = 0.3;
    g.connect(key, "then", up, "in");
    g.connect(up, "finished", down, "in");
    REQUIRE(compile_graph_to_lua(g).ok());
    f.write("hop.aegraph", graph_to_json(g));

    ScriptVM&    vm = f.start();
    const Entity e = f.spawn("hop.aegraph");
    InputState   in{};
    vm.set_input(&in);
    vm.update(0.05f);
    for (int press = 0; press < 3; ++press) { // three hops 0.1 s apart: they overlap mid-air
        in.keys[static_cast<usize>(Key::Space)] = ButtonState::Pressed;
        vm.update(0.05f);
        in.keys[static_cast<usize>(Key::Space)] = ButtonState::Released;
        vm.update(0.05f);
    }
    f32 highest = 0.0f;
    for (int i = 0; i < 40; ++i) {
        vm.update(0.05f);
        highest = std::max(highest, f.world.get<TransformComponent>(e).local.position.y);
    }
    CHECK(highest > 1.0f); // the overlapping hops stacked up
    CHECK(f.world.get<TransformComponent>(e).local.position.y == doctest::Approx(0.0f).epsilon(1e-4));
    CHECK(vm.error_count() == 0);
    vm.set_input(nullptr);
}

// ---- loops, state, events, entity / physics / math nodes -----------------------------------------
namespace {
// Small builder: nodes by type, literals by pin, wires by "pin names".
struct B {
    VisualGraph g;
    u32         node(std::string_view type) {
        const u32 id = g.add_node(type);
        REQUIRE(id != 0);
        return id;
    }
    void lit(u32 n, const char* pin, GraphValue v) { g.find(n)->values[pin] = std::move(v); }
    void wire(u32 a, const char* out, u32 b, const char* in) {
        INFO(g.find(a)->type << "." << out << " -> " << g.find(b)->type << "." << in);
        REQUIRE(g.connect(a, out, b, in));
    }
    void var(const char* name, PinType type, GraphValue v) { g.variables.push_back({ name, type, std::move(v) }); }
    u32  get(const char* name) {
        const u32 n = node("data.get_variable");
        g.find(n)->variable = name;
        return n;
    }
    u32 set(const char* name) {
        const u32 n = node("action.set_variable");
        g.find(n)->variable = name;
        return n;
    }
    // text variable: name = name .. tostring(value wired from `src`.`pin`); returns the exec node.
    u32 log(const char* name, u32 src, const char* pin) {
        const u32 s = set(name);
        const u32 join = node("text.join");
        const u32 g0 = get(name);
        wire(g0, "value", join, "a");
        wire(src, pin, join, "b");
        wire(join, "text", s, "value");
        return s;
    }
    // Same with a literal.
    u32 mark(const char* name, const char* text) {
        const u32 s = set(name);
        const u32 join = node("text.join");
        const u32 g0 = get(name);
        wire(g0, "value", join, "a");
        lit(join, "b", std::string(text));
        wire(join, "text", s, "value");
        return s;
    }
    void write(ScriptFixture& f, const char* file) {
        const GraphCompileResult c = compile_graph_to_lua(g, file);
        INFO(c.lua);
        for (const GraphError& e : c.errors) {
            INFO(e.node << ": " << e.message);
            CHECK(false);
        }
        REQUIRE(c.ok());
        f.write(file, graph_to_json(g));
    }
};

std::string text_of(ScriptVM& vm, Entity e, const char* field) { return std::get<std::string>(*vm.get_field(e, field)); }
} // namespace

TEST_CASE("visual script: graphs saved before these nodes compile to the same Lua") {
    const auto file = paths::content_dir() / "scripts" / "graphs" / "spin_and_hop.aegraph";
    const auto g = load_graph(file);
    REQUIRE(g);
    const std::string expected = R"lua(-- Generated by the Aether visual script compiler from graphs/spin_and_hop.aegraph.
-- Edit the graph in the editor, not this code.
properties = {
    spin_speed = 45.0,
}

function on_start(self)
end

function on_update(self, dt)
    do local t = self.entity if t and t:valid() then t:rotate(Quat.angle_axis(math.rad((self.spin_speed * time.dt)), (Vec3(0.0, 1.0, 0.0)):normalized())) end end
    if input.available() then
        if input.key_pressed("space") then
            do local t = self.entity if t and t:valid() then
                local dur, ease, t0 = math.max(0.25, 0.001), true, time.time
                local delta, done = Vec3(0.0, 1.0, 0.0), 0.0
                timer.every(0.0001, function(h)
                    local k = math.min((time.time - t0) / dur, 1.0)
                    local s = ease and k * k * (3.0 - 2.0 * k) or k
                    if t:valid() then t:set_position(t:position() + delta * (s - done)) end
                    done = s
                    if k >= 1.0 then
                        h:cancel()
                        do local t = self.entity if t and t:valid() then
                            local dur, ease, t0 = math.max(0.3, 0.001), true, time.time
                            local delta, done = Vec3(0.0, -1.0, 0.0), 0.0
                            timer.every(0.0001, function(h)
                                local k = math.min((time.time - t0) / dur, 1.0)
                                local s = ease and k * k * (3.0 - 2.0 * k) or k
                                if t:valid() then t:set_position(t:position() + delta * (s - done)) end
                                done = s
                                if k >= 1.0 then
                                    h:cancel()
                                    log.info(tostring("hop!"))
                                end
                            end)
                        end end
                    end
                end)
            end end
        end
    end
end
)lua";
    CHECK(compile_graph_to_lua(*g, "graphs/spin_and_hop.aegraph").lua == expected);
}

TEST_CASE("visual script: every node type compiles and runs") {
    for (const NodeDef& d : node_library()) {
        CAPTURE(d.type);
        ScriptFixture f;
        B             b;
        b.var("v", PinType::Number, 0.0);
        const bool is_event = d.type.starts_with("event.");
        const u32  n = b.node(d.type);
        auto       print_of = [&](u32 src, const std::string& pin) {
            const u32 p = b.node("action.print");
            b.wire(src, pin.c_str(), p, "value");
            return p;
        };
        const bool has_exec_in = !d.inputs.empty() && d.inputs.front().type == PinType::Exec;
        const u32  start = b.node("event.start");
        if (d.type == "util.reroute") {
            const u32 p = b.node("action.print");
            b.wire(start, "then", n, "in");
            b.wire(n, "out", p, "in");
        } else if (has_exec_in) {
            b.wire(start, "then", n, "in");
            for (usize i = 1; i < d.inputs.size(); ++i) { // reset / open / close / toggle
                if (d.inputs[i].type == PinType::Exec) {
                    const u32 t = b.node("event.timer");
                    b.wire(t, "then", n, d.inputs[i].name.c_str());
                }
            }
        }
        if (d.type == "action.clone") { // cloning Self on start would never end
            const u32 none = b.node("data.find_entity");
            b.lit(none, "name", std::string("nobody"));
            b.wire(none, "entity", n, "source");
        }
        // Every exec output prints; data outputs are printed on the first exec output's path.
        std::string first_exec;
        u32         tail = 0;
        for (const PinDef& p : d.outputs) {
            if (p.type == PinType::Exec) {
                const u32 pr = b.node("action.print");
                b.wire(n, p.name.c_str(), pr, "in");
                if (first_exec.empty()) {
                    first_exec = p.name;
                    tail = pr;
                }
            }
        }
        for (const PinDef& p : d.outputs) {
            if (p.type == PinType::Exec || d.type == "util.reroute") {
                continue;
            }
            const u32 pr = print_of(n, p.name);
            if (first_exec.empty()) {
                b.wire(start, "then", pr, "in");
            } else {
                b.wire(tail, "then", pr, "in");
                tail = pr;
            }
        }
        (void)is_event;
        b.write(f, "n.aegraph");
        ScriptVM&    vm = f.start();
        const Entity e = f.spawn("n.aegraph");
        vm.update(0.1f);
        vm.fixed_update(0.02f);
        vm.update(1.5f);
        CHECK(vm.error_count() == 0);
        if (vm.instance_state(e) != ScriptInstanceState::None) { // Destroy Entity removes itself
            CHECK(vm.instance_state(e) == ScriptInstanceState::Running);
        }
        // The same graph as a debug build must load too.
        vm.set_graph_trace(true);
        vm.update(0.1f);
        CHECK(vm.error_count() == 0);
    }
}

TEST_CASE("visual script: loops, nested index scope, while cap and for each child") {
    ScriptFixture f;
    B             b;
    b.var("log", PinType::String, std::string());
    b.var("go", PinType::Bool, true);
    const u32 start = b.node("event.start");
    const u32 outer = b.node("flow.for_loop");
    b.lit(outer, "first", 1.0);
    b.lit(outer, "last", 2.0);
    const u32 inner = b.node("flow.for_loop");
    b.lit(inner, "first", 0.0);
    b.wire(outer, "index", inner, "last"); // inner bound depends on the outer index
    b.wire(start, "then", outer, "in");
    b.wire(outer, "body", inner, "in");
    const u32 lo = b.log("log", outer, "index");
    const u32 li = b.log("log", inner, "index");
    b.wire(inner, "body", lo, "in");
    b.wire(lo, "then", li, "in");
    const u32 children = b.node("flow.for_each_child");
    b.wire(outer, "done", children, "in");
    const u32 name = b.node("data.get_name");
    b.wire(children, "child", name, "target");
    const u32 ln = b.log("log", name, "name");
    b.wire(children, "body", ln, "in");
    const u32 loop = b.node("flow.while");
    const u32 go = b.get("go");
    b.wire(go, "value", loop, "condition");
    b.wire(children, "done", loop, "in");
    const u32 stop = b.set("go");
    b.lit(stop, "value", false);
    b.wire(loop, "body", stop, "in");
    const u32 after = b.mark("log", "!");
    b.wire(loop, "done", after, "in");
    b.write(f, "loops.aegraph");

    ScriptVM&    vm = f.start();
    const Entity e = f.spawn("loops.aegraph");
    f.world.create_child(e, "kid");
    vm.update(0.1f);
    CHECK(vm.error_count() == 0);
    // outer 1: inner 0..1; outer 2: inner 0..2
    CHECK(text_of(vm, e, "log") == "1011202122kid!");

    B w; // a condition that never becomes false stops at the cap
    w.var("n", PinType::Number, 0.0);
    const u32 s = w.node("event.start");
    const u32 forever = w.node("flow.while");
    w.lit(forever, "condition", true);
    w.wire(s, "then", forever, "in");
    const u32 inc = w.set("n");
    const u32 add = w.node("math.add");
    w.lit(add, "b", 1.0);
    w.wire(w.get("n"), "value", add, "a");
    w.wire(add, "result", inc, "value");
    w.wire(forever, "body", inc, "in");
    w.write(f, "forever.aegraph");
    const Entity e2 = f.spawn("forever.aegraph");
    vm.update(0.1f);
    CHECK(vm.error_count() == 0);
    CHECK(std::get<f64>(*vm.get_field(e2, "n")) == 10000.0);

    B bad; // the index does not exist after the loop
    const u32 s2 = bad.node("event.start");
    const u32 l2 = bad.node("flow.for_loop");
    const u32 p = bad.node("action.print");
    bad.wire(s2, "then", l2, "in");
    bad.wire(l2, "done", p, "in");
    bad.wire(l2, "index", p, "value");
    CHECK(has_error(compile_graph_to_lua(bad.g), "execution path"));
}

TEST_CASE("visual script: do once, gate, flip flop, cooldown and retriggerable delay") {
    ScriptFixture f;
    B             b;
    for (const char* v : { "once", "gate", "flip", "cool", "late" }) {
        b.var(v, PinType::String, std::string());
    }
    // Each test event drives one state node.
    auto on = [&](const char* name) {
        const u32 ev = b.node("event.custom");
        b.lit(ev, "name", std::string(name));
        return ev;
    };
    const u32 once = b.node("flow.do_once");
    b.wire(on("once"), "then", once, "in");
    b.wire(on("reset"), "then", once, "reset");
    b.wire(once, "then", b.mark("once", "x"), "in");

    const u32 gate = b.node("flow.gate");
    b.lit(gate, "start_open", false);
    b.wire(on("gate"), "then", gate, "in");
    b.wire(on("open"), "then", gate, "open");
    b.wire(on("close"), "then", gate, "close");
    b.wire(on("toggle"), "then", gate, "toggle");
    b.wire(gate, "then", b.mark("gate", "x"), "in");

    const u32 flip = b.node("flow.flip_flop");
    b.wire(on("flip"), "then", flip, "in");
    b.wire(flip, "a", b.mark("flip", "a"), "in");
    b.wire(flip, "b", b.mark("flip", "b"), "in");

    const u32 cool = b.node("flow.cooldown");
    b.lit(cool, "seconds", 1.0);
    b.wire(on("cool"), "then", cool, "in");
    b.wire(cool, "then", b.mark("cool", "y"), "in");
    b.wire(cool, "blocked", b.mark("cool", "n"), "in");

    const u32 retrigger = b.node("flow.retrigger_delay");
    b.lit(retrigger, "seconds", 0.5);
    b.wire(on("late"), "then", retrigger, "in");
    b.wire(retrigger, "then", b.mark("late", "x"), "in");
    b.write(f, "state.aegraph");

    ScriptVM&    vm = f.start();
    const Entity e = f.spawn("state.aegraph");
    vm.update(0.1f);
    auto emit = [&](const char* name) { vm.emit_event(name); };
    emit("once");
    emit("once");
    CHECK(text_of(vm, e, "once") == "x");
    emit("reset");
    emit("once");
    CHECK(text_of(vm, e, "once") == "xx");

    emit("gate"); // closed at start
    CHECK(text_of(vm, e, "gate") == "");
    emit("open");
    emit("gate");
    emit("close");
    emit("gate");
    emit("toggle");
    emit("gate");
    CHECK(text_of(vm, e, "gate") == "xx");

    emit("flip");
    emit("flip");
    emit("flip");
    CHECK(text_of(vm, e, "flip") == "aba");

    emit("cool");
    emit("cool");
    vm.update(1.1f);
    emit("cool");
    CHECK(text_of(vm, e, "cool") == "yny");

    emit("late");
    vm.update(0.3f);
    emit("late"); // restarts the wait
    vm.update(0.3f);
    CHECK(text_of(vm, e, "late") == "");
    vm.update(0.3f);
    vm.update(0.3f);
    CHECK(text_of(vm, e, "late") == "x");
    CHECK(vm.error_count() == 0);
}

TEST_CASE("visual script: collision, trigger, payload, fixed update, mouse and destroy events") {
    ScriptFixture f;
    B             b;
    b.var("log", PinType::String, std::string());
    auto record = [&](const char* event, const char* text) {
        const u32 ev = b.node(event);
        const u32 m = b.mark("log", text);
        b.wire(ev, "then", m, "in");
        return ev;
    };
    // Collision Begin logs the other's name and the speed; End, Trigger Enter / Exit log a letter.
    const u32 hit = b.node("event.collision_begin");
    const u32 name = b.node("data.get_name");
    b.wire(hit, "other", name, "target");
    const u32 ln = b.log("log", name, "name");
    const u32 ls = b.log("log", hit, "speed");
    b.wire(hit, "then", ln, "in");
    b.wire(ln, "then", ls, "in");
    record("event.collision_end", "E");
    record("event.trigger_enter", "T");
    record("event.trigger_exit", "X");
    const u32 msg = b.node("event.custom");
    b.lit(msg, "name", std::string("score"));
    const u32 lv = b.log("log", msg, "value");
    b.wire(msg, "then", lv, "in");
    record("event.fixed_update", "f");
    record("event.mouse_pressed", "m");
    const u32 gone = b.node("event.destroy");
    const u32 emit = b.node("action.emit_event");
    b.lit(emit, "name", std::string("died"));
    b.lit(emit, "payload", std::string("bye"));
    b.wire(gone, "then", emit, "in");
    b.write(f, "events.aegraph");

    B l; // hears "died" and, on a timer, sends a number payload
    l.var("log", PinType::String, std::string());
    const u32 died = l.node("event.custom");
    l.lit(died, "name", std::string("died"));
    l.wire(died, "then", l.log("log", died, "value"), "in");
    const u32 t = l.node("event.timer");
    l.lit(t, "seconds", 0.05);
    const u32 once = l.node("flow.do_once");
    const u32 send = l.node("action.emit_event");
    l.lit(send, "name", std::string("score"));
    const u32 seven = l.node("math.add");
    l.lit(seven, "a", 7.0);
    l.wire(t, "then", once, "in");
    l.wire(once, "then", send, "in");
    l.wire(seven, "result", send, "payload");
    l.write(f, "listener.aegraph");

    ScriptVM&    vm = f.start();
    const Entity e = f.spawn("events.aegraph");
    const Entity ear = f.spawn("listener.aegraph", "Ear");
    const Entity ball = f.world.create("Ball");
    vm.update(0.1f); // start
    vm.update(0.1f); // the timer's payload
    CHECK(text_of(vm, e, "log") == "7.0");
    REQUIRE(vm.set_field(e, "log", std::string()));

    auto contact = [&](const char* what, Entity a, Entity other, bool trigger) {
        const ScriptProperty p[] = { { "a", a }, { "b", other }, { "trigger", trigger }, { "speed", 2.5 },
                                     { "point", Vec3(0.0f) }, { "normal", Vec3(0.0f, 1.0f, 0.0f) } };
        vm.emit_event(std::string("physics.contact_") + what, p);
    };
    contact("begin", ball, e, false); // either side of the pair counts
    contact("begin", ball, ear, false); // not ours
    contact("end", e, ball, false);
    contact("begin", e, ball, true);
    contact("end", e, ball, true);
    CHECK(text_of(vm, e, "log") == "Ball2.5ETX");

    REQUIRE(vm.set_field(e, "log", std::string()));
    InputState in{};
    vm.set_input(&in);
    vm.fixed_update(0.02f);
    in.mouse[static_cast<usize>(MouseButton::Left)] = ButtonState::Pressed;
    vm.update(0.1f);
    CHECK(text_of(vm, e, "log") == "fm");
    vm.set_input(nullptr);

    f.world.destroy(e);
    vm.update(0.1f);
    CHECK(text_of(vm, ear, "log") == "bye");
    CHECK(vm.error_count() == 0);
}

TEST_CASE("visual script: particle nodes") {
    ScriptFixture f;
    B             b;
    const u32     start = b.node("event.start");
    const u32     stop = b.node("action.stop_particles");
    const u32     play = b.node("action.play_particles");
    const u32     burst = b.node("action.burst_particles");
    b.lit(burst, "count", 12.0);
    b.wire(start, "then", stop, "in");
    b.wire(stop, "then", play, "in");
    b.wire(play, "then", burst, "in");
    b.write(f, "fx.aegraph");
    ScriptVM&    vm = f.start();
    const Entity e = f.spawn("fx.aegraph");
    f.world.add<ParticleEmitterComponent>(e);
    vm.update(0.016f);
    CHECK(vm.instance_state(e) == ScriptInstanceState::Running);
    const auto& c = f.world.get<ParticleEmitterComponent>(e);
    CHECK(c.playing);
    CHECK(c.restart == 1);
    CHECK(c.burst_total == 12);
}

TEST_CASE("visual script: entity, light, clone and math nodes") {
    ScriptFixture f;
    B             b;
    b.var("out", PinType::String, std::string());
    const u32 start = b.node("event.start");
    u32       tail = start;
    auto      then = [&](u32 n) {
        b.wire(tail, "then", n, "in");
        tail = n;
    };
    const u32 color = b.node("action.set_light_color");
    b.lit(color, "color", Vec3(1.0f, 0.0f, 0.0f));
    then(color);
    const u32 power = b.node("action.set_light_intensity");
    b.lit(power, "intensity", 42.0);
    then(power);
    const u32 tag = b.node("action.set_tag");
    b.lit(tag, "tag", 7.9);
    then(tag);
    const u32 rename = b.node("action.set_name");
    b.lit(rename, "name", std::string("Renamed"));
    then(rename);
    auto print = [&](u32 src, const char* pin) {
        const u32 s = b.log("out", src, pin);
        const u32 sep = b.mark("out", " ");
        then(s);
        then(sep);
    };
    print(b.node("data.get_tag"), "tag");
    print(b.node("data.get_name"), "name");
    auto binary = [&](const char* type, f64 x, f64 y) {
        const u32 n = b.node(type);
        b.lit(n, "a", x);
        b.lit(n, "b", y);
        return n;
    };
    print(binary("math.modulo", 7.0, 3.0), "result");
    print(binary("math.power", 2.0, 3.0), "result");
    for (const char* type : { "math.round", "math.floor", "math.ceil" }) {
        const u32 n = b.node(type);
        b.lit(n, "value", 2.5);
        print(n, "result");
    }
    const u32 sel = binary("math.select", 1.0, 2.0);
    b.lit(sel, "condition", false);
    print(sel, "result");
    const u32 fmt = b.node("text.format_number");
    b.lit(fmt, "value", 3.14159);
    b.lit(fmt, "decimals", 2.0);
    print(fmt, "text");
    const u32 lerp = b.node("vector.lerp");
    b.lit(lerp, "b", Vec3(2.0f, 4.0f, 6.0f));
    const u32 dir = b.node("vector.direction");
    b.lit(dir, "to", Vec3(0.0f, 0.0f, 5.0f));
    const u32 vsel = b.node("vector.select");
    b.wire(lerp, "result", vsel, "a");
    b.wire(dir, "direction", vsel, "b");
    print(vsel, "result");
    print(dir, "direction");
    const u32 chance = b.node("math.random_bool");
    b.lit(chance, "chance", 1.0);
    print(chance, "result");
    // Clone a template to a position and name the copy.
    const u32 tmpl = b.node("data.find_entity");
    b.lit(tmpl, "name", std::string("Template"));
    const u32 clone = b.node("action.clone");
    b.wire(tmpl, "entity", clone, "source");
    b.lit(clone, "position", Vec3(1.0f, 2.0f, 3.0f));
    then(clone);
    const u32 named = b.node("action.set_name");
    b.lit(named, "name", std::string("Copy"));
    b.wire(clone, "entity", named, "target");
    then(named);
    const u32 valid = b.node("data.is_valid");
    b.wire(clone, "entity", valid, "target");
    print(valid, "valid");
    // Physics / audio nodes without those subsystems do nothing (raycast takes 'miss').
    for (const char* type : { "action.apply_impulse", "action.set_velocity", "action.play_sound" }) {
        then(b.node(type));
    }
    const u32 ray = b.node("action.raycast");
    b.wire(tail, "then", ray, "in");
    b.wire(ray, "miss", b.mark("out", "miss"), "in");
    b.write(f, "nodes.aegraph");

    ScriptVM&    vm = f.start();
    const Entity e = f.spawn("nodes.aegraph");
    f.world.add<LightComponent>(e);
    const Entity t = f.world.create("Template");
    f.world.add<LightComponent>(t);
    vm.update(0.1f);
    CHECK(vm.error_count() == 0);
    CHECK(f.world.get<LightComponent>(e).color == Vec3(1.0f, 0.0f, 0.0f));
    CHECK(f.world.get<LightComponent>(e).intensity == doctest::Approx(42.0f));
    CHECK(f.world.get<TagComponent>(e).tag == 7u);
    const Entity copy = scene::find_by_name(f.world, "Copy");
    REQUIRE((copy != kNullEntity));
    CHECK(f.world.has<LightComponent>(copy));
    CHECK(scene::world_position(f.world, copy) == Vec3(1.0f, 2.0f, 3.0f));
    CHECK(text_of(vm, e, "out") ==
          "7 Renamed 1.0 8.0 3 2 3 2.0 3.14 Vec3(1, 2, 3) Vec3(0, 0, 1) true true miss");
}

TEST_CASE("visual script: reroute nodes are transparent") {
    ScriptFixture f;
    B             b;
    b.var("out", PinType::String, std::string());
    const u32 start = b.node("event.start");
    const u32 r1 = b.node("util.reroute");
    const u32 r2 = b.node("util.reroute");
    const u32 rd = b.node("util.reroute");
    const u32 s = b.set("out");
    // Exec through two reroutes, wired in either order; data through one.
    b.wire(r1, "out", r2, "in");
    b.wire(start, "then", r1, "in");
    b.wire(r2, "out", s, "in");
    CHECK(b.g.pin_type(*b.g.find(r2), "out", true) == PinType::Exec);
    const u32 join = b.node("text.join");
    b.lit(join, "a", std::string("ok"));
    b.wire(rd, "out", s, "value");
    CHECK(b.g.pin_type(*b.g.find(rd), "in", false) == PinType::String);
    b.wire(join, "text", rd, "in");
    const u32 num = b.node("math.add");
    CHECK_FALSE(b.g.connect(rd, "out", num, "a")); // it carries a string
    CHECK_FALSE(b.g.connect(r2, "out", r1, "in")); // a ring of reroutes
    const u32 pos = b.node("data.get_position");
    const u32 r3 = b.node("util.reroute");
    b.wire(r3, "out", num, "a");
    CHECK_FALSE(b.g.connect(pos, "position", r3, "in")); // vector into a number consumer
    b.write(f, "r.aegraph");
    ScriptVM&    vm = f.start();
    const Entity e = f.spawn("r.aegraph");
    vm.update(0.1f);
    CHECK(vm.error_count() == 0);
    CHECK(text_of(vm, e, "out") == "ok");
}

TEST_CASE("visual script: comments round trip and do not change the code") {
    VisualGraph g = make_starter_graph();
    const std::string before = compile_graph_to_lua(g).lua;
    CHECK(graph_to_json(g).find("comments") == std::string::npos);
    g.comments.push_back({ 1, Vec2(-10.0f, 5.0f), Vec2(400.0f, 250.0f), "spin \"it\"" });
    const auto back = graph_from_json(graph_to_json(g));
    REQUIRE(back);
    REQUIRE(back->comments.size() == 1);
    CHECK(back->comments[0].title == "spin \"it\"");
    CHECK(back->comments[0].size == Vec2(400.0f, 250.0f));
    CHECK(compile_graph_to_lua(*back).lua == before);
}

TEST_CASE("visual script: a debug build records the wires that ran") {
    ScriptFixture f;
    B             b;
    const u32     update = b.node("event.update");
    const u32     branch = b.node("flow.branch");
    b.lit(branch, "condition", true);
    const u32 yes = b.node("action.print");
    const u32 no = b.node("action.print");
    b.wire(update, "then", branch, "in");
    b.wire(branch, "true", yes, "in");
    b.wire(branch, "false", no, "in");
    b.write(f, "trace.aegraph");
    CHECK(compile_graph_to_lua(b.g).lua.find("__gt") == std::string::npos);

    ScriptVM&    vm = f.start();
    const Entity e = f.spawn("trace.aegraph");
    vm.update(0.1f);
    CHECK(vm.graph_trace("trace.aegraph").empty());
    vm.set_graph_trace(true); // reloads the running graph
    vm.update(0.1f);
    const auto hits = vm.graph_trace("trace.aegraph");
    auto       ran = [&](u32 node, u32 output) {
        return std::any_of(hits.begin(), hits.end(),
                           [&](const auto& h) { return h.first == graph_trace_key(node, output); });
    };
    CHECK(ran(update, 0));
    CHECK(ran(branch, 0));
    CHECK_FALSE(ran(branch, 1));
    CHECK(hits.size() == 2);
    vm.set_graph_trace(false);
    CHECK(vm.graph_trace("trace.aegraph").empty());
    vm.update(0.1f);
    CHECK(vm.instance_state(e) == ScriptInstanceState::Running);
    CHECK(vm.error_count() == 0);
}

namespace {
// Stand-ins for the gameplay module's `ui`, `save` and `game` tables: every call is appended to
// `calls`, ui.button answers `clicked` and save.read answers `readable`.
constexpr std::string_view kStubs = R"lua(
calls, store, clicked, readable = {}, {}, false, true
local function show(v)
    if type(v) == "number" then return string.format("%g", v) end
    if type(v) == "string" then return "'" .. v .. "'" end
    if type(v) == "userdata" then return string.format("vec(%g,%g,%g)", v.x, v.y, v.z) end
    if type(v) ~= "table" then return tostring(v) end
    local keys = {}
    for k in pairs(v) do keys[#keys + 1] = k end
    table.sort(keys)
    local out = {}
    for _, k in ipairs(keys) do out[#out + 1] = (type(k) == "string" and k .. "=" or "") .. show(v[k]) end
    return "{" .. table.concat(out, " ") .. "}"
end
local function record(name, ...)
    local args = {}
    for i = 1, select("#", ...) do args[i] = show((select(i, ...))) end
    calls[#calls + 1] = name .. "(" .. table.concat(args, ", ") .. ")"
end
ui_stub, save_stub, game_stub = {}, {}, {}
for _, f in ipairs({ "text", "bar", "panel", "image" }) do ui_stub[f] = function(...) record(f, ...) end end
ui_stub.button = function(...) record("button", ...) return clicked end
save_stub.set = function(k, v) record("set", k, v) store[k] = v end
save_stub.get = function(k, d) if store[k] == nil then return d end return store[k] end
save_stub.has = function(k) return store[k] ~= nil end
save_stub.write = function(slot) record("write", slot) return true end
save_stub.read = function(slot) record("read", slot) if readable then return true end end
game_stub.restart = function() record("restart") end
game_stub.quit = function() record("quit") end
game_stub.load_scene = function(p) record("load_scene", p) end
game_stub.time_scale = function(x) record("time_scale", x) return x end
game_stub.name = function() return "Stub Game" end
)lua";

void install_stubs(ScriptVM& vm) {
    sol::state& lua = lua_state(vm);
    REQUIRE(lua.safe_script(kStubs, sol::script_pass_on_error).valid());
    for (const char* name : { "ui", "save", "game" }) {
        register_module(vm, name, lua[std::string(name) + "_stub"]);
    }
}

// The recorded calls, one per line; clears the list.
std::string take_calls(ScriptVM& vm) {
    sol::state&       lua = lua_state(vm);
    const std::string out = lua.safe_script("local s = table.concat(calls, '\\n') calls = {} return s");
    return out;
}
} // namespace

TEST_CASE("visual script: UI nodes pass their pins to ui.* and Button runs 'clicked'") {
    ScriptFixture f;
    B             b;
    const u32     update = b.node("event.update");
    const u32     panel = b.node("ui.panel");
    const u32     text = b.node("ui.text");
    b.lit(text, "text", std::string("hi"));
    b.lit(text, "anchor", std::string("top"));
    const u32 bar = b.node("ui.bar");
    b.lit(bar, "value", 0.5);
    const u32 image = b.node("ui.image");
    const u32 button = b.node("ui.button");
    b.lit(button, "label", std::string("Go"));
    const u32 quit = b.node("game.quit");
    const u32 scale = b.node("game.time_scale");
    b.lit(scale, "scale", 0.0);
    b.wire(update, "then", panel, "in");
    b.wire(panel, "then", text, "in");
    b.wire(text, "then", bar, "in");
    b.wire(bar, "then", image, "in");
    b.wire(image, "then", button, "in");
    b.wire(button, "clicked", quit, "in");
    b.wire(button, "then", scale, "in");
    b.write(f, "ui.aegraph");
    ScriptVM& vm = f.start();
    install_stubs(vm);
    f.spawn("ui.aegraph");
    vm.update(0.1f);
    CHECK(take_calls(vm) ==
          "panel({anchor='center' color={0.05 0.07 0.11 0.8} size={400 300} x=0 y=0})\n"
          "text('hi', {anchor='top' color=vec(1,1,1) size=36 x=32 y=24})\n"
          "bar(0.5, {anchor='top_left' color=vec(0.25,0.8,0.45) size={320 24} x=32 y=72})\n"
          "image('textures/icon.png', {anchor='top_left' color=vec(1,1,1) size={0 0} x=0 y=0})\n"
          "button('Go', {anchor='center' color=vec(0.16,0.4,0.78) font_size=36 size={240 64} x=0 y=0})\n"
          "time_scale(0)");
    lua_state(vm)["clicked"] = true;
    vm.update(0.1f);
    CHECK(take_calls(vm).ends_with("x=0 y=0})\nquit()\ntime_scale(0)"));
    CHECK(vm.error_count() == 0);
}

TEST_CASE("visual script: save and game nodes call save.* and game.*") {
    ScriptFixture f;
    B             b;
    b.var("seen", PinType::String, std::string());
    const u32 start = b.node("event.start");
    const u32 read = b.node("save.read");
    const u32 missing = b.mark("seen", "missing;");
    const u32 loaded = b.mark("seen", "loaded;");
    b.wire(start, "then", read, "in");
    b.wire(read, "success", loaded, "in");
    b.wire(read, "failed", missing, "in");

    // wins = Load Value("wins", default 2) + 1; also a typed bool and a text.
    const u32 timer = b.node("event.timer");
    b.lit(timer, "seconds", 0.05);
    const u32 load = b.node("save.get");
    b.lit(load, "key", std::string("wins"));
    b.lit(load, "default", std::string("2"));
    const u32 plus = b.node("math.add");
    b.lit(plus, "b", 1.0);
    b.wire(load, "value", plus, "a");
    const u32 store = b.node("save.set");
    b.lit(store, "key", std::string("wins"));
    b.wire(plus, "result", store, "value");
    const u32 flag = b.node("save.set");
    b.lit(flag, "key", std::string("flag"));
    b.lit(flag, "value", std::string("true"));
    const u32 name = b.node("save.set");
    b.lit(name, "key", std::string("name"));
    const u32 game_name = b.node("game.name");
    b.wire(game_name, "name", name, "value");
    const u32 write = b.node("save.write");
    const u32 has = b.node("save.has");
    b.lit(has, "key", std::string("wins"));
    const u32 branch = b.node("flow.branch");
    b.wire(has, "has", branch, "condition");
    const u32 next = b.node("game.load_scene");
    const u32 restart = b.node("game.restart");
    b.wire(timer, "then", store, "in");
    b.wire(store, "then", flag, "in");
    b.wire(flag, "then", name, "in");
    b.wire(name, "then", write, "in");
    b.wire(write, "then", branch, "in");
    b.wire(branch, "true", next, "in");
    b.wire(next, "then", restart, "in");
    b.write(f, "save.aegraph");

    ScriptVM& vm = f.start();
    install_stubs(vm);
    const Entity e = f.spawn("save.aegraph");
    vm.update(0.01f);
    CHECK(take_calls(vm) == "read('slot1')");
    CHECK(text_of(vm, e, "seen") == "loaded;");
    vm.update(0.06f);
    CHECK(take_calls(vm) ==
          "set('wins', 3)\nset('flag', true)\nset('name', 'Stub Game')\nwrite('slot1')\n"
          "load_scene('scenes/level2.aescene')\nrestart()");
    vm.update(0.06f); // the stored value is used from now on
    CHECK(take_calls(vm).starts_with("set('wins', 4)"));
    CHECK(vm.error_count() == 0);

    // A missing slot takes 'failed'.
    ScriptFixture f2;
    f2.write("save.aegraph", graph_to_json(b.g));
    ScriptVM& vm2 = f2.start();
    install_stubs(vm2);
    lua_state(vm2)["readable"] = false;
    const Entity e2 = f2.spawn("save.aegraph");
    vm2.update(0.01f);
    CHECK(text_of(vm2, e2, "seen") == "missing;");
}

TEST_CASE("visual script: the shipped demo graphs compile, and the ball game scores and wins") {
    for (const char* file : { "catch_the_balls.aegraph", "spin_and_hop.aegraph" }) {
        const auto g = load_graph(paths::content_dir() / "scripts" / "graphs" / file);
        REQUIRE(g);
        CHECK(compile_graph_to_lua(*g).ok());
    }
    const auto g = load_graph(paths::content_dir() / "scripts" / "graphs" / "catch_the_balls.aegraph");
    ScriptFixture f;
    f.write("catch.aegraph", graph_to_json(*g));
    ScriptVM& vm = f.start();
    install_stubs(vm);
    const Entity ball = f.world.create("Ball");
    const Entity goal = f.spawn("catch.aegraph", "Goal");
    f.world.add<LightComponent>(goal);
    vm.update(0.1f);
    CHECK(f.world.get<TagComponent>(ball).tag == 1u);
    std::vector<Entity> balls;
    f.world.registry().view<const NameComponent>().each([&](Entity e, const NameComponent& n) {
        if (n.name == "Ball" && e != ball) {
            balls.push_back(e);
        }
    });
    REQUIRE(balls.size() == 3);
    for (const Entity b : balls) {
        const ScriptProperty p[] = { { "a", goal }, { "b", b }, { "trigger", true } };
        vm.emit_event("physics.contact_begin", p);
        vm.update(0.1f);
    }
    CHECK(std::get<f64>(*vm.get_field(goal, "score")) == 3.0);
    CHECK(f.world.get<LightComponent>(goal).color == Vec3(0.2f, 1.0f, 0.3f));
    CHECK_FALSE(f.world.valid(balls[0]));
    CHECK(vm.error_count() == 0);

    // The win is counted and written once, the HUD is drawn and Restart restarts.
    CHECK(lua_state(vm)["store"]["wins"].get<f64>() == 1.0);
    (void)take_calls(vm);
    lua_state(vm)["clicked"] = true;
    vm.update(0.1f);
    const std::string frame = take_calls(vm);
    INFO(frame);
    for (const char* part : { "text('Score: 3 / 3'", "bar(1,", "text('You win!'", "text('Wins: 1'", "button('Restart'" }) {
        CAPTURE(part);
        CHECK(frame.find(part) != std::string::npos);
    }
    CHECK(frame.find("restart()") != std::string::npos);
    CHECK(frame.find("write(") == std::string::npos);
}

TEST_CASE("visual script: mouse capture and mouse delta nodes") {
    ScriptFixture f;
    B             b;
    const u32     start   = b.node("event.start");
    const u32     capture = b.node("input.capture_mouse");
    const u32     update  = b.node("event.update");
    const u32     delta   = b.node("input.mouse_delta");
    const u32     move    = b.node("ui.bar");
    b.wire(start, "then", capture, "in");
    b.wire(update, "then", move, "in");
    b.wire(delta, "x", move, "value");
    b.write(f, "look.aegraph");
    ScriptVM& vm = f.start();
    install_stubs(vm);
    InputState in{};
    in.cursor_delta = Vec2(0.5f, 0.0f);
    vm.set_input(&in);
    f.spawn("look.aegraph");
    vm.update(0.1f);
    CHECK(f.eval_as<bool>("input.mouse_captured()"));
    CHECK(take_calls(vm).starts_with("bar(0.5,"));
    CHECK(vm.error_count() == 0);
    vm.set_input(nullptr);
}
