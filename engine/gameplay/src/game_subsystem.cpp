// game_subsystem.cpp — game UI host, save folder and scene flow (see game_subsystem.h).
#include "aether/gameplay/game_subsystem.h"

#include "aether/assets/asset_manager.h"
#include "aether/core/log.h"
#include "aether/core/paths.h"
#include "aether/core/paths_ext.h"
#include "aether/gameplay/application.h"
#include "aether/rhi/device.h"
#include "aether/rhi/imgui.h"
#include "aether/scene/scene_serializer.h"
#include "aether/scene/world.h"
#include "game_ui.h"
#include "save_game.h"

#include "aether/core/input.h"
#include "aether/core/window.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <optional>

namespace aether::gameplay {

namespace fs = std::filesystem;

struct GameSubsystem::Impl {
    Application& app;
    GameUi       ui;
    SaveStore    saves;
    std::string  name;
    fs::path     save_base;

    std::string                scene;          // running scene (content-relative), "" if unsaved
    std::string                session_scene;  // play-in-editor origin ...
    std::string                snapshot;       // ... and its edited contents
    std::optional<std::string> pending;        // scene to load
    bool                       quit = false;
    std::function<void()>      quit_handler;
    f32                        time_scale = 1.0f;
    MouseCapture               capture;
    u64                        script_errors = 0;
    bool                       was_captured  = false;
    bool                       restore_pointer = false; // ImGui needs the cursor position again

    struct Image {
        rhi::TextureHandle texture;
        u64                id = 0;
        Vec2               size{ 0.0f };
    };
    std::map<std::string, Image, std::less<>> images;
    ImFont*                                   font    = nullptr;
    bool                                      overlay = true;

    explicit Impl(Application& a) : app(a) {}

    [[nodiscard]] fs::path content_root() const {
        return app.desc().content_root.empty() ? paths::content_dir() : app.desc().content_root;
    }
    [[nodiscard]] std::string relative(const fs::path& p) const {
        if (p.empty() || p.is_relative()) {
            return p.lexically_normal().generic_string();
        }
        const fs::path rel = p.lexically_normal().lexically_relative(content_root().lexically_normal());
        return paths::to_utf8(rel.empty() || *rel.begin() == ".." ? p : rel);
    }
    void update_save_root() {
        fs::path    base = save_base.empty() ? paths::cache_dir() / "saves" : save_base;
        const char* env  = std::getenv("AETHER_SAVE_DIR");
        if (env != nullptr && env[0] != '\0') {
            base = env;
        }
        std::string folder = sanitize_save_name(name);
        saves.set_root(base / (folder.empty() ? std::string("Game") : folder));
    }
};

GameSubsystem::GameSubsystem(Application& app) : impl_(std::make_unique<Impl>(app)) {
    set_name(app.desc().window.title);
    impl_->scene = impl_->relative(app.desc().startup_scene);
}

GameSubsystem::~GameSubsystem() = default;

void GameSubsystem::on_update(FrameContext&) {
    // Engine kind, added before scripting: clears last frame's commands before scripts record new
    // ones. While the simulation is paused (editor) the last commands stay on screen.
    if (impl_->app.simulation_enabled()) {
        impl_->ui.begin_frame();
    }
}

void GameSubsystem::on_shutdown() {
    for (auto& [path, image] : impl_->images) {
        if (image.id != 0) {
            rhi::imgui_remove_texture(impl_->app.device(), image.id);
        }
        if (image.texture.is_valid()) {
            impl_->app.device().destroy(image.texture);
        }
    }
    impl_->images.clear();
    impl_->font = nullptr;
}

void GameSubsystem::set_name(std::string name) {
    impl_->name = std::move(name);
    impl_->update_save_root();
}

const std::string& GameSubsystem::game_name() const noexcept { return impl_->name; }

void GameSubsystem::set_save_base(fs::path base) {
    impl_->save_base = std::move(base);
    impl_->update_save_root();
}

SaveStore& GameSubsystem::saves() noexcept { return impl_->saves; }
GameUi&    GameSubsystem::ui() noexcept { return impl_->ui; }
bool       GameSubsystem::has_ui() const noexcept { return !impl_->ui.commands().empty(); }

Result<void> GameSubsystem::request_load_scene(std::string_view scene) {
    const fs::path rel = fs::path(std::u8string(scene.begin(), scene.end())).lexically_normal();
    if (rel.empty() || rel.has_root_path() || *rel.begin() == ".." || rel.extension() != ".aescene") {
        return Error{ ErrorCode::InvalidArgument, "expected a content-relative .aescene path" };
    }
    const std::string name = paths::to_utf8(rel.generic_u8string());
    std::error_code   ec;
    if (!(name == impl_->session_scene && !impl_->snapshot.empty()) &&
        !fs::is_regular_file(impl_->content_root() / rel, ec)) {
        return Error{ ErrorCode::NotFound, "no such scene: " + name };
    }
    impl_->pending = name;
    return {};
}

void GameSubsystem::request_restart() { impl_->pending = impl_->scene; }
void GameSubsystem::request_quit() { impl_->quit = true; }
void GameSubsystem::set_quit_handler(std::function<void()> handler) { impl_->quit_handler = std::move(handler); }

const std::string& GameSubsystem::current_scene() const noexcept { return impl_->scene; }

void GameSubsystem::set_time_scale(f32 scale) {
    impl_->time_scale = std::isfinite(scale) ? std::clamp(scale, 0.0f, 10.0f) : 1.0f;
}

f32 GameSubsystem::time_scale() const noexcept { return impl_->time_scale; }

void GameSubsystem::apply_pending() {
    Impl& s = *impl_;
    if (s.quit) {
        s.quit = false;
        s.pending.reset();
        if (s.quit_handler) {
            s.quit_handler();
        } else {
            s.app.request_exit(0);
        }
        return;
    }
    if (!s.pending) {
        return;
    }
    const std::string target = std::move(*s.pending);
    s.pending.reset();
    const std::string previous = s.scene;

    auto load = [&s](const std::string& scene) {
        return s.app.reload_world([&](World& w) -> Result<void> {
            if (scene == s.session_scene && !s.snapshot.empty()) {
                auto r = scene::load_scene_from_string(w, s.snapshot);
                return r ? Result<void>{} : Result<void>{ r.error() };
            }
            if (scene.empty()) {
                return Error{ ErrorCode::NotFound, "the scene was never saved" };
            }
            auto r = scene::load_scene(w, s.content_root() / fs::path(std::u8string(scene.begin(), scene.end())));
            return r ? Result<void>{} : Result<void>{ r.error() };
        });
    };
    set_time_scale(1.0f);
    s.ui.reset();
    s.capture.request(false); // every scene starts with a free mouse
    apply_mouse_capture();
    s.scene = target;
    if (auto r = load(target); !r) {
        AE_LOG_ERROR("Game", "loading '{}' failed: {}; reloading '{}'", target, r.error().message, previous);
        s.scene = previous;
        if (auto back = load(previous); !back) {
            AE_LOG_ERROR("Game", "reloading '{}' failed: {}", previous, back.error().message);
        }
        return;
    }
    AE_LOG_INFO("Game", "scene '{}' ({} entities)", target, s.app.world().entity_count());
}

MouseCapture& GameSubsystem::mouse_capture() noexcept { return impl_->capture; }

void GameSubsystem::apply_mouse_capture() {
    Window&    window = impl_->app.window();
    const bool was    = mouse_captured();
    window.set_cursor_mode(impl_->capture.active() ? CursorMode::Captured : CursorMode::Normal);
    impl_->restore_pointer = impl_->restore_pointer || (was && !mouse_captured());
}

void GameSubsystem::request_mouse_capture(bool captured) {
    impl_->capture.request(captured);
    apply_mouse_capture();
}

bool GameSubsystem::mouse_captured() const { return impl_->app.window().cursor_mode() == CursorMode::Captured; }

void GameSubsystem::update_mouse_capture(u64 script_errors) {
    Impl& s = *impl_;
    if (script_errors > s.script_errors && s.capture.requested()) {
        AE_LOG_WARN("Game", "a script failed: releasing the mouse");
        s.capture.request(false); // a broken script may be the one that would have let go
    }
    s.script_errors = script_errors;
    const InputState& in = Input::state();
    // The cursor came back to where it was, but ImGui still holds the last position it was told
    // about while captured: without this a click before the next mouse motion goes astray.
    if (s.restore_pointer && !mouse_captured() && ImGui::GetCurrentContext() != nullptr) {
        ImGuiIO& io  = ImGui::GetIO();
        ImVec2   pos = ImVec2(in.cursor.x, in.cursor.y);
        if ((io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable) != 0) {
            const ImVec2 origin = ImGui::GetMainViewport()->Pos;
            pos                 = ImVec2(pos.x + origin.x, pos.y + origin.y);
        }
        io.AddMousePosEvent(pos.x, pos.y);
        s.restore_pointer = false;
    }
    s.capture.update(s.app.window().focused(), in.mouse[static_cast<usize>(MouseButton::Left)] == ButtonState::Pressed);
    apply_mouse_capture();
    s.was_captured = mouse_captured();
}

bool GameSubsystem::mouse_was_captured() const noexcept { return impl_->was_captured; }

void GameSubsystem::begin_session(const fs::path& scene, std::string snapshot) {
    end_session();
    impl_->saves.clear();
    impl_->scene         = impl_->relative(scene);
    impl_->session_scene = impl_->scene;
    impl_->snapshot      = std::move(snapshot);
}

void GameSubsystem::end_session() {
    impl_->pending.reset();
    impl_->quit = false;
    impl_->snapshot.clear();
    impl_->session_scene.clear();
    impl_->ui.reset();
    impl_->time_scale = 1.0f;
    impl_->capture.reset();
    apply_mouse_capture();
}

void GameSubsystem::set_overlay_enabled(bool enabled) { impl_->overlay = enabled; }

void GameSubsystem::draw(ImDrawList* list, const Vec2& origin, const Vec2& size, bool hovered) {
    if (list == nullptr) {
        return;
    }
    // A scalable font for game text, added once (after the host's default font exists).
    if (impl_->font == nullptr) {
        impl_->font = ImGui::GetIO().Fonts->AddFontDefaultVector();
    }
    const ImVec2 m = ImGui::GetMousePos();
    UiInput      in;
    in.mouse    = Vec2(m.x, m.y) - origin;
    in.hovered  = hovered;
    in.down     = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    in.pressed  = ImGui::IsMouseClicked(ImGuiMouseButton_Left, false);
    in.released = ImGui::IsMouseReleased(ImGuiMouseButton_Left);
    if (mouse_captured()) {
        in = UiInput{}; // a hidden, locked cursor points at nothing
    }
    impl_->ui.set_surface(size);
    impl_->ui.feed_input(in);
    impl_->ui.render(*list, origin, size, impl_->font);
}

void GameSubsystem::draw_overlay() {
    if (!impl_->overlay) {
        return;
    }
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    // Background list: over the rendered game, under any tool window.
    draw(ImGui::GetBackgroundDrawList(), Vec2(vp->Pos.x, vp->Pos.y), Vec2(vp->Size.x, vp->Size.y),
         !ImGui::GetIO().WantCaptureMouse);
}

u64 GameSubsystem::image(std::string_view path, Vec2& size) {
    Impl& s = *impl_;
    if (const auto it = s.images.find(path); it != s.images.end()) {
        size = it->second.size;
        return it->second.id;
    }
    if (ImGui::GetCurrentContext() == nullptr || s.images.size() >= 128) {
        return 0;
    }
    Impl::Image& out = s.images[std::string(path)]; // failures are cached too (one warning)
    auto         ref = s.app.assets().load_sync<assets::TextureData>(StringView(path));
    const assets::TextureData* data = ref.get();
    if (data == nullptr || data->width == 0 || data->height == 0 || data->is_cubemap) {
        AE_LOG_WARN("Game", "ui.image: cannot load '{}'", path);
        return 0;
    }
    // ImGui draws in sRGB space: sample colour textures without decoding them.
    rhi::Format format = rhi::Format::RGBA8Unorm;
    usize       bytes  = usize{ data->width } * data->height * 4;
    if (data->format == assets::TextureFormat::BC7_SRGB || data->format == assets::TextureFormat::BC7_UNORM) {
        format = rhi::Format::BC7Unorm;
        bytes  = usize{ (data->width + 3) / 4 } * ((data->height + 3) / 4) * 16;
    } else if (data->format != assets::TextureFormat::RGBA8_SRGB && data->format != assets::TextureFormat::RGBA8_UNORM) {
        AE_LOG_WARN("Game", "ui.image: '{}' has an unsupported format", path);
        return 0;
    }
    if (data->pixels.size() < bytes) {
        return 0;
    }
    rhi::TextureDesc td;
    td.format     = format;
    td.width      = data->width;
    td.height     = data->height;
    td.usage      = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst;
    td.debug_name = "GameUi.Image";
    out.texture   = s.app.device().create_texture(td);
    if (!out.texture.is_valid()) {
        return 0;
    }
    s.app.device().update_texture(out.texture, ByteSpan(reinterpret_cast<const byte*>(data->pixels.data()), bytes), false);
    out.id   = rhi::imgui_add_texture(s.app.device(), out.texture, rhi::SamplerHandle{});
    out.size = Vec2(static_cast<f32>(data->width), static_cast<f32>(data->height));
    size     = out.size;
    return out.id;
}

} // namespace aether::gameplay
