// Game UI layout / hit testing, save slots and the `ui` / `save` / `game` script modules.
// Scene switching and time scale need the running application: the editor self-test covers them.
#include "aether/gameplay/application.h"
#include "aether/gameplay/game_subsystem.h"
#include "game_ui.h"
#include "save_game.h"
#if AE_WITH_SCRIPTING
#    include "aether/scene/world.h"
#    include "aether/scripting/script_vm.h"
#    include "game_lua_bindings.h"
#endif

#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

using namespace aether;
using namespace aether::gameplay;
namespace fs = std::filesystem;

namespace {

struct TempDir {
    fs::path path = fs::temp_directory_path() /
                    ("aether-game-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    TempDir() { fs::create_directories(path); }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

UiCommand button_at(UiAnchor anchor, Vec2 offset, const char* label = "Go") {
    UiCommand c;
    c.anchor = anchor;
    c.offset = offset;
    c.size   = Vec2(200.0f, 100.0f);
    c.text   = label;
    return c;
}

} // namespace

TEST_CASE("ui layout: virtual resolution, anchors and offsets") {
    CHECK(ui_virtual_size(Vec2(1280.0f, 720.0f)).x == doctest::Approx(1920.0f));
    CHECK(ui_virtual_size(Vec2(1000.0f, 1000.0f)).x == doctest::Approx(1080.0f));
    CHECK(ui_virtual_size(Vec2(0.0f, 0.0f)).y == kUiVirtualHeight);

    const Vec2 screen(1920.0f, 1080.0f), box(200.0f, 100.0f);
    CHECK(ui_layout(UiAnchor::TopLeft, Vec2(10, 20), box, screen).min == Vec2(10, 20));
    CHECK(ui_layout(UiAnchor::Center, Vec2(0), box, screen).min == Vec2(860, 490));
    CHECK(ui_layout(UiAnchor::BottomRight, Vec2(-10, -20), box, screen).max == Vec2(1910, 1060));
    CHECK(ui_layout(UiAnchor::Top, Vec2(0), box, screen).min == Vec2(860, 0));
    CHECK(ui_layout(UiAnchor::Top, Vec2(0), box, screen, UiAlign::Left).min.x == 960.0f);
    CHECK(ui_anchor_from_name("bottom_left") == UiAnchor::BottomLeft);
    CHECK_FALSE(ui_anchor_from_name("middle").has_value());

    // Truncation never splits a UTF-8 sequence.
    const std::string long_text = std::string(kMaxUiText - 1, 'a') + "\xC3\xA9 tail";
    CHECK(ui_truncate(long_text).size() == kMaxUiText - 1);
}

TEST_CASE("ui buttons click on release, in surface pixels, topmost first") {
    GameUi ui;
    ui.set_surface(Vec2(960.0f, 540.0f)); // half scale: a centred 200x100 button covers 430..530 x 245..295
    auto frame = [&](Vec2 mouse, bool pressed, bool released, bool hovered = true) {
        ui.feed_input(UiInput{ mouse, hovered, pressed, pressed, released });
        ui.begin_frame();
        return ui.button(button_at(UiAnchor::Center, Vec2(0)));
    };
    const Vec2 inside(480.0f, 270.0f), outside(300.0f, 270.0f);
    CHECK_FALSE(frame(inside, true, false));
    CHECK(frame(inside, false, true));
    CHECK_FALSE(frame(inside, false, false));
    // Press outside, release inside; and the other way round.
    CHECK_FALSE(frame(outside, true, false));
    CHECK_FALSE(frame(inside, false, true));
    CHECK_FALSE(frame(inside, true, false));
    CHECK_FALSE(frame(outside, false, true));
    // Press and release within one frame; not when something covers the surface.
    CHECK(frame(inside, true, true));
    CHECK_FALSE(frame(inside, true, true, false));

    // Two overlapping buttons: only the one drawn last reacts.
    bool under = false, over = false;
    for (int i = 0; i < 3; ++i) {
        ui.feed_input(UiInput{ inside, true, i == 1, i == 1, i == 2 });
        ui.begin_frame();
        under = ui.button(button_at(UiAnchor::Center, Vec2(0), "under")) || under;
        over  = ui.button(button_at(UiAnchor::Center, Vec2(0), "over")) || over;
    }
    CHECK(over);
    CHECK_FALSE(under);

    ui.reset();
    for (usize i = 0; i < kMaxUiCommands + 10; ++i) {
        ui.push(UiCommand{});
    }
    CHECK(ui.commands().size() == kMaxUiCommands);
}

TEST_CASE("save store: round trip, corruption, names") {
    CHECK(sanitize_save_name("slot 1") == "slot 1");
    CHECK(sanitize_save_name("../../etc/passwd") == "______etc_passwd");
    CHECK(sanitize_save_name("..").empty());
    CHECK(sanitize_save_name("   ").empty());
    CHECK(sanitize_save_name("con") == "_con");
    CHECK(sanitize_save_name("COM3") == "_COM3");
    CHECK(sanitize_save_name(std::string(200, 'x')).size() == 64);

    TempDir   dir;
    SaveStore store;
    store.set_root(dir.path / "saves");
    CHECK(store.slots().empty());
    CHECK_FALSE(store.read("one"));
    CHECK(store.set("level", 3));
    CHECK(store.write("one"));
    CHECK(store.write("two"));
    CHECK(store.set("level", 4));
    CHECK(store.write("one")); // replaces the file
    CHECK(store.slots() == std::vector<std::string>{ "one", "two" });
    store.clear();
    CHECK(store.read("one"));
    CHECK(store.get("level")->get<int>() == 4);
    CHECK_FALSE(fs::exists(dir.path / "saves" / "one.json.tmp"));

    const char* bad[] = { "", "{", "not json", "[1,2]", "{\"format\":\"other\",\"version\":1,\"data\":{}}",
                          "{\"format\":\"aether.save\",\"version\":99,\"data\":{}}",
                          "{\"format\":\"aether.save\",\"version\":\"1\",\"data\":{}}",
                          "{\"format\":\"aether.save\",\"version\":1,\"data\":5}" };
    for (const char* text : bad) {
        std::ofstream(dir.path / "saves" / "bad.json", std::ios::trunc) << text;
        CHECK_FALSE(store.read("bad"));
    }
    std::ofstream(dir.path / "saves" / "bad.json", std::ios::trunc) << std::string(100000, '[');
    CHECK_FALSE(store.read("bad"));
    CHECK(store.get("level")->get<int>() == 4); // a failed read keeps the store
    CHECK(store.erase_slot("bad"));
    CHECK_FALSE(store.erase_slot("bad"));
}

#if AE_WITH_SCRIPTING
TEST_CASE("scripts use ui, save and game; bad arguments are ordinary Lua errors") {
    TempDir     dir;
    AppDesc     desc;
    desc.content_root  = AE_TEST_CONTENT_DIR;
    desc.startup_scene = "scenes/showcase.aescene";
    Application   app(desc); // never initialised: no window needed
    GameSubsystem game(app);
    game.set_save_base(dir.path);
    game.set_name("Unit: Test");
    CHECK(game.saves().root().filename() == "Unit_ Test");
    CHECK(game.current_scene() == "scenes/showcase.aescene");

    World               world;
    scripting::ScriptVM vm(world);
    register_game_lua_bindings(vm, &game);

    auto run = [&vm](const char* code) {
        auto r = vm.run_string(code);
        CHECK_MESSAGE(r.has_value(), (r ? "" : r.error().message));
    };
    run(R"(
        ui.text("Score " .. 3, { anchor = "top_right", x = -20, size = 48, color = {1, 0.5, 0} })
        ui.text(42)
        ui.panel({ anchor = "center", size = {400, 200} })
        ui.rect({ size = Vec2(10, 10), color = Vec4(1, 0, 0, 0.5) })
        ui.bar(2.5, { size = {100, 10} })
        ui.image("nope.png")
        assert(ui.button("Go", { anchor = "bottom" }) == false)
        ui.text(string.rep("x", 1000000))
        local w, h = ui.size()
        assert(h == 1080 and w == 1920)
    )");
    CHECK(game.ui().commands().size() == 8);
    CHECK(game.ui().commands()[4].value == 1.0f);
    CHECK(game.ui().commands().back().text.size() == kMaxUiText);

    run(R"(
        save.set("flag", true); save.set("count", 7); save.set("ratio", 0.5); save.set("who", "B\xC3\xB6b")
        save.set("pos", Vec3(1, 2, 3))
        save.set("tree", { list = {1, 2, {3}}, map = { [5] = "five", name = "n", ["$x"] = 1 }, empty = {} })
        assert(save.has("flag") and not save.has("nope"))
        assert(save.get("nope") == nil and save.get("nope", 9) == 9)
        assert(save.write("slot/1"))
        save.set("count", 100); save.delete("flag")
        assert(save.read("slot/1") == true)
        assert(save.get("flag") == true and save.get("who") == "B\xC3\xB6b" and save.get("ratio") == 0.5)
        assert(math.type(save.get("count")) == "integer" and save.get("count") == 7)
        assert(save.get("pos") == Vec3(1, 2, 3))
        local t = save.get("tree")
        assert(#t.list == 3 and t.list[3][1] == 3 and t.map[5] == "five" and t.map.name == "n" and t.map["$x"] == 1)
        assert(next(t.empty) == nil)
        assert(save.slots()[1] == "slot_1")
        assert(save.read("never") == nil)
        save.set("flag", nil); assert(not save.has("flag"))
        assert(save.erase("slot/1") and #save.slots() == 0)

        assert(game.time_scale() == 1)
        game.time_scale(0); assert(game.time_scale() == 0)
        game.time_scale(1000); assert(game.time_scale() == 10)
        game.time_scale(1)
        assert(game.name() == "Unit: Test")
        game.load_scene("scenes/showcase.aescene")
        game.restart()
        game.quit()
    )");

    for (const char* bad : { "ui.text({})", "ui.text('a', 5)", "ui.text('a', { x = 0/0 })", "ui.bar(0/0)",
                             "ui.text('a', { anchor = 'middle' })", "ui.rect({ size = 'big' })",
                             "ui.rect({ color = {1} })", "ui.button(nil)", "save.set(1, 2)", "save.set('k', print)",
                             "save.set('k', 1/0)", "local t = {}; t.t = t; save.set('k', t)", "save.set('k', '\\xff')",
                             "save.write('..')", "game.time_scale(0/0)", "game.load_scene('../x.aescene')",
                             "game.load_scene('/etc/x.aescene')", "game.load_scene('scenes/none.aescene')",
                             "game.load_scene('scripts/rotator.lua')" }) {
        INFO(bad);
        CHECK_FALSE(vm.run_string(bad).has_value());
    }
    CHECK(vm.run_string("assert(save.get('k') == nil)").has_value());
}
#endif
