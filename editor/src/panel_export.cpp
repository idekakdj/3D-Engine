// panel_export.cpp — File > Export Game... (see export_dialog.h).
#include "export_dialog.h"

#include "editor_app.h"
#include "graph_editor.h"

#include "aether/core/log.h"
#include "aether/core/paths.h"
#include "aether/core/paths_ext.h"
#include "aether/runtime/project.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>

namespace aether::editor {
namespace {

std::filesystem::path from_utf8(const std::string& s) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

bool input_text(const char* label, std::string& value) {
    char buf[1024] = {};
    std::snprintf(buf, sizeof(buf), "%s", value.c_str());
    if (!ImGui::InputText(label, buf, sizeof(buf))) {
        return false;
    }
    value = buf;
    return true;
}

std::string megabytes(u64 bytes) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    return buf;
}

void warning_text(const std::string& text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.75f, 0.3f, 1.0f));
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

void issue_list(const char* id, const std::vector<runtime::ExportIssue>& issues) {
    const f32 line = ImGui::GetTextLineHeightWithSpacing();
    if (ImGui::BeginChild(id, ImVec2(0.0f, line * static_cast<f32>(std::min<usize>(issues.size() * 2 + 1, 7))),
                          ImGuiChildFlags_Borders)) {
        for (const runtime::ExportIssue& i : issues) {
            ImGui::TextWrapped("%s: %s", i.file.c_str(), i.message.c_str());
        }
    }
    ImGui::EndChild();
}

} // namespace

ExportDialog::~ExportDialog() {
    cancel();
    if (thread_.joinable()) {
        thread_.join();
    }
}

void ExportDialog::set_name(const std::string& value) {
    const bool title_follows = title.empty() || title == name;
    const bool output_follows = output.empty() || output == default_output_;
    name            = value;
    default_output_ = paths::to_utf8(runtime::default_export_dir(name));
    if (title_follows) {
        title = name;
    }
    if (output_follows) {
        output = default_output_;
    }
}

void ExportDialog::open(EditorApp& app) {
    if (stage_ == Stage::Running) {
        return;
    }
    error_.clear();
    note_.clear();
    report_.reset();
    if (app.play_state_ != PlayState::Edit) {
        app.stop();
        note_ = "Play was stopped: the game is exported as the scene is in the editor.";
    }

    runtime::ProjectDesc project;
    if (!app.options_.project_file.empty()) {
        if (auto p = runtime::load_project(app.options_.project_file)) {
            project = std::move(*p);
        } else {
            note_ = p.error().message;
        }
    }
    project.content_root = app.content_root(); // what the editor shows is what ships
    set_project(std::move(project), app.content_relative_string(app.scene_path_));
}

void ExportDialog::set_project(runtime::ProjectDesc project, std::string current_scene) {
    if (stage_ == Stage::Running) {
        return;
    }
    project_       = std::move(project);
    scenes_        = runtime::list_scenes(project_.content_root);
    script_errors_ = runtime::check_scripts(project_.content_root);

    auto has = [&](const std::string& s) { return std::find(scenes_.begin(), scenes_.end(), s) != scenes_.end(); };
    scene    = paths::to_utf8(std::filesystem::path(project_.startup_scene.generic_u8string()));
    if (!has(scene)) {
        scene = std::move(current_scene);
    }
    if (!has(scene)) {
        scene = scenes_.empty() ? std::string() : scenes_.front();
    }
    name.clear();
    title.clear();
    output.clear();
    set_name(project_.name);
    title      = project_.window.title.empty() ? name : project_.window.title;
    width      = static_cast<int>(project_.window.width);
    height     = static_cast<int>(project_.window.height);
    fullscreen = project_.fullscreen;
    stage_     = Stage::Form;
}

bool ExportDialog::start(EditorApp& app) {
    if (stage_ != Stage::Form) {
        return false;
    }
    error_.clear();
    runtime::ExportSettings s;
    s.project               = project_;
    s.project.name          = name;
    s.project.startup_scene = from_utf8(scene);
    s.project.window.title  = title.empty() ? name : title;
    s.project.window.width  = static_cast<u32>(std::clamp(width, 320, 16384));
    s.project.window.height = static_cast<u32>(std::clamp(height, 200, 16384));
    s.project.fullscreen    = fullscreen;
    s.game_name             = name;
    s.output_dir            = from_utf8(output);
    const std::filesystem::path self = runtime::executable_path();
    std::filesystem::path       player = self.parent_path() / "aether-player";
    player += self.extension();
    s.player_exe  = player; // the shipped player next to the editor, never the editor itself
    s.engine_root = paths::engine_root();
    s.zip         = zip;

    if (scene.empty()) {
        error_ = "the project has no scene to start with: save one first";
        return false;
    }
    if (auto r = runtime::validate_export_target(s.output_dir, s.project.content_root, s.engine_root); !r) {
        error_ = r.error().message;
        return false;
    }
    // Unsaved work would silently be missing from the game.
    if (app.history_.dirty()) {
        if (app.scene_path_.empty()) {
            error_ = "save the scene first (File > Save As)";
            return false;
        }
        if (!app.save_scene(app.scene_path_)) {
            error_ = "the scene could not be saved (see the console)";
            return false;
        }
    }
    if (app.graph_editor_ && app.graph_editor_->is_open() && app.graph_editor_->dirty() && !app.graph_editor_->save()) {
        error_ = "the open visual script could not be saved (see the console)";
        return false;
    }

    control_ = std::make_unique<runtime::ExportControl>();
    done_    = false;
    result_.reset();
    failure_.clear();
    stage_  = Stage::Running;
    thread_ = std::thread([this, s = std::move(s)]() {
        auto r = runtime::export_game(s, control_.get());
        if (r) {
            result_ = std::move(*r);
        } else {
            failure_ = r.error().message;
        }
        done_ = true;
    });
    return true;
}

void ExportDialog::cancel() {
    if (control_) {
        control_->cancel = true;
    }
}

void ExportDialog::close() {
    if (stage_ != Stage::Running) {
        stage_ = Stage::Closed;
    }
}

void ExportDialog::poll() {
    if (stage_ != Stage::Running || !done_) {
        return;
    }
    thread_.join();
    report_ = std::move(result_);
    error_  = std::move(failure_);
    stage_  = Stage::Finished;
    if (!report_) {
        AE_LOG_WARN("Export", "{}", error_);
        return;
    }
    for (const runtime::ExportIssue& i : report_->issues) {
        AE_LOG_WARN("Export", "{}: {}", i.file, i.message);
    }
    for (const std::string& w : report_->warnings) {
        AE_LOG_WARN("Export", "{}", w);
    }
    if (open_when_done && !report_->cancelled) {
        if (auto r = runtime::open_folder(report_->output_dir); !r) {
            AE_LOG_WARN("Export", "{}", r.error().message);
        }
    }
}

void ExportDialog::draw(EditorApp& app) {
    poll();
    constexpr const char* kTitle = "Export Game";
    if (stage_ == Stage::Closed) {
        return;
    }
    if (!ImGui::IsPopupOpen(kTitle)) {
        ImGui::OpenPopup(kTitle);
    }
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(ImGui::GetFontSize() * 42.0f, vp->WorkSize.x), 0.0f));
    if (!ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }
    if (stage_ == Stage::Form) {
        draw_form(app);
    } else if (stage_ == Stage::Running) {
        const u32 total = control_->total.load();
        const u32 done  = control_->done.load();
        ImGui::Text("%s...", control_->stage().c_str());
        char counts[48];
        std::snprintf(counts, sizeof(counts), "%u / %u", done, total);
        ImGui::ProgressBar(total != 0 ? static_cast<f32>(done) / static_cast<f32>(total) : 0.0f, ImVec2(-1.0f, 0.0f), counts);
        ImGui::BeginDisabled(control_->cancel.load());
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            cancel();
        }
        ImGui::EndDisabled();
    } else {
        draw_result();
    }
    if (stage_ == Stage::Closed) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void ExportDialog::draw_form(EditorApp& app) {
    if (!note_.empty()) {
        warning_text(note_);
    }
    ImGui::PushItemWidth(-ImGui::GetFontSize() * 9.0f); // room for the labels on the right
    std::string edited = name;
    if (input_text("Game name", edited)) {
        set_name(edited);
    }
    if (ImGui::BeginCombo("Start scene", scene.c_str())) {
        for (const std::string& s : scenes_) {
            if (ImGui::Selectable(s.c_str(), s == scene)) {
                scene = s;
            }
        }
        ImGui::EndCombo();
    }
    input_text("Window title", title);
    int size[2] = { width, height };
    if (ImGui::InputInt2("Window size", size)) {
        width  = size[0];
        height = size[1];
    }
    ImGui::Checkbox("Start in fullscreen", &fullscreen);
    input_text("Output folder", output);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", output.c_str());
    }
    ImGui::PopItemWidth();
    ImGui::Checkbox("Also create a .zip", &zip);
    ImGui::Checkbox("Open folder when done", &open_when_done);
    ImGui::TextDisabled("Creates %s%s, which runs on other PCs without Aether.", runtime::sanitize_game_name(name).c_str(),
                        paths::to_utf8(runtime::executable_path().extension()).c_str());

    if (!script_errors_.empty()) {
        ImGui::Separator();
        warning_text("These scripts have errors and will not work in the game:");
        issue_list("##scripterrors", script_errors_);
    }

    const std::filesystem::path out = from_utf8(output);
    const auto target = runtime::validate_export_target(out, project_.content_root, paths::engine_root());
    if (!target) {
        warning_text(target.error().message);
    } else if (runtime::inspect_export_dir(out) == runtime::ExportDirState::PreviousExport) {
        ImGui::TextWrapped("The earlier export in this folder will be replaced.");
    }
    const bool graph_dirty = app.graph_editor_ && app.graph_editor_->is_open() && app.graph_editor_->dirty();
    const bool unsaved     = app.history_.dirty() || graph_dirty;
    const bool untitled    = app.history_.dirty() && app.scene_path_.empty();
    if (untitled) {
        warning_text("The new scene has never been saved. Close this window and use File > Save As first.");
    } else if (unsaved) {
        warning_text("There are unsaved changes. They are saved before exporting.");
    }
    if (!error_.empty()) {
        warning_text(error_);
    }
    ImGui::Separator();
    ImGui::BeginDisabled(!target || untitled || scene.empty());
    if (ImGui::Button(unsaved && !untitled ? "Save and export" : "Export")) {
        start(app);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        close();
    }
}

void ExportDialog::draw_result() {
    if (!report_) {
        warning_text("The export failed: " + error_);
    } else if (report_->cancelled) {
        ImGui::TextWrapped("Export cancelled. Nothing was changed.");
    } else {
        ImGui::TextWrapped("Exported to %s", paths::to_utf8(report_->output_dir).c_str());
        ImGui::Text("%u files, %s", report_->files, megabytes(report_->bytes).c_str());
        if (!report_->zip.empty()) {
            ImGui::TextWrapped("Zip: %s (%s)", paths::to_utf8(report_->zip).c_str(), megabytes(report_->zip_bytes).c_str());
        }
        ImGui::TextWrapped("Run %s by double-clicking it.", paths::to_utf8(report_->executable.filename()).c_str());
        if (!report_->issues.empty()) {
            ImGui::Separator();
            warning_text("Problems in the project (the game may not work as expected):");
            issue_list("##issues", report_->issues);
        }
        for (const std::string& w : report_->warnings) {
            warning_text(w);
        }
    }
    ImGui::Separator();
    if (report_ && !report_->cancelled) {
        if (ImGui::Button("Open folder")) {
            if (auto r = runtime::open_folder(report_->output_dir); !r) {
                error_ = r.error().message;
            }
        }
        ImGui::SameLine();
    }
    if (ImGui::Button("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        close();
    }
    if (report_ && !error_.empty()) {
        warning_text(error_);
    }
}

} // namespace aether::editor
