// aether/gameplay/game_subsystem.h — what a game needs besides physics and sound: the in-game UI
// (`ui` in Lua), save games (`save`) and game flow (`game`). See content/scripts/README.md.
//
// The Application adds one GameSubsystem (SubsystemKind::Engine, so it survives scene reloads).
// Scripts record UI commands during their update; the host draws them in the same frame's UI
// phase (draw_overlay() over the whole window, or draw() into a rectangle). Scene changes and
// quitting are only recorded by scripts and applied by apply_pending() between frames.
//
// Thread-affinity: main thread only.
#pragma once

#include "aether/core/error.h"
#include "aether/core/math.h"
#include "aether/core/subsystem.h"
#include "aether/core/types.h"
#include "aether/gameplay/mouse_capture.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

struct ImDrawList;

namespace aether::gameplay {

class Application;
class GameUi;    // src/game_ui.h
class SaveStore; // src/save_game.h

class GameSubsystem final : public ISubsystem {
public:
    explicit GameSubsystem(Application& app);
    ~GameSubsystem() override;

    [[nodiscard]] const char* name() const override { return "Game"; }
    void on_update(FrameContext& ctx) override;
    void on_shutdown() override;

    // ---- identity / saves -------------------------------------------------------------------------
    // The game's name: game.name() and the save folder <base>/<name>. The base is env
    // AETHER_SAVE_DIR, else what set_save_base() got (hosts pass <Documents>/Aether Saves), else
    // <user cache>/saves. Saves never go next to the game files.
    void                             set_name(std::string name);
    [[nodiscard]] const std::string& game_name() const noexcept;
    void                             set_save_base(std::filesystem::path base);
    [[nodiscard]] SaveStore&         saves() noexcept;

    // ---- flow ---------------------------------------------------------------------------------------
    // Content-relative ".aescene" path. Fails (nothing is queued) if it is not an existing scene.
    [[nodiscard]] Result<void> request_load_scene(std::string_view scene);
    void                       request_restart();
    void                       request_quit();
    // Applies a queued quit / scene change. Call between frames only.
    void apply_pending();
    // What quit does (default: Application::request_exit). The editor stops Play instead.
    void set_quit_handler(std::function<void()> handler);
    // Content-relative path of the running scene ("" for an unsaved one).
    [[nodiscard]] const std::string& current_scene() const noexcept;
    // Scales the delta time of the simulation (0 = pause; scripts still update, with dt 0).
    void              set_time_scale(f32 scale);
    [[nodiscard]] f32 time_scale() const noexcept;

    // Play-in-editor: `snapshot` is the edited scene; restart() (and loading `scene` again) use it
    // instead of the file. end_session() forgets queued requests, UI and time scale.
    void begin_session(const std::filesystem::path& scene, std::string snapshot);
    void end_session();

    // ---- mouse capture (see mouse_capture.h) --------------------------------------------------------
    [[nodiscard]] MouseCapture& mouse_capture() noexcept;
    // Puts the window's cursor mode in line with mouse_capture(). Call after changing it.
    void apply_mouse_capture();
    // input.set_mouse_captured: request + apply.
    void               request_mouse_capture(bool captured);
    [[nodiscard]] bool mouse_captured() const; // the window has the mouse right now
    // Start of a frame (the Application calls it): focus, re-capture click, and a release when a
    // script failed since the last call (`script_errors`: the VM's running count).
    void update_mouse_capture(u64 script_errors);
    // The state at that point, before this frame's scripts ran (the player's Esc handling).
    [[nodiscard]] bool mouse_was_captured() const noexcept;

    // ---- UI -----------------------------------------------------------------------------------------
    [[nodiscard]] GameUi& ui() noexcept;
    [[nodiscard]] bool    has_ui() const noexcept; // scripts recorded something to draw
    // Draws this frame's commands into the rectangle (ImGui coordinates), clipped to it, and reads
    // the mouse for ui.button (`hovered`: nothing else is in front of the rectangle).
    void draw(ImDrawList* list, const Vec2& origin, const Vec2& size, bool hovered);
    // draw() over the whole main window, unless the host turned it off (the editor does).
    void set_overlay_enabled(bool enabled);
    void draw_overlay();
    // ImGui texture id of a content texture (0 if unavailable) and its size in pixels.
    [[nodiscard]] u64 image(std::string_view path, Vec2& size);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace aether::gameplay
