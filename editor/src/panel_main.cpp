// panel_main.cpp — dock layout, main menu, toolbar, shortcuts and the open/save dialog.
#include "editor_app.h"
#include "export_dialog.h"
#include "graph_editor.h"

#include "aether/core/crash.h"
#include "aether/core/input.h"
#include "aether/core/log.h"
#include "aether/core/paths.h"
#include "aether/editor/prefab.h"
#include "aether/rhi/device_ext.h"
#include "aether/runtime/export.h"
#include "aether/scene/components.h"
#include "aether/scene/hierarchy_utils.h"
#include "aether/scene/world.h"

#include <imgui.h> // before ImGuizmo.h, which does not include it
#include <ImGuizmo.h>
#include <imgui_internal.h> // DockBuilder

#include <cmath>
#include <algorithm>
#include <cstdio>

namespace aether::editor {

void EditorApp::draw_dockspace() {
    const ImGuiID dock_id = ImGui::DockSpaceOverViewport(ImGui::GetID("EditorDockSpace"), ImGui::GetMainViewport());
    if (dock_built_ && !reset_layout_) {
        return;
    }
    dock_built_ = true;
    // Default layout on first use (an imgui.ini layout, if any, has already been applied) or on
    // View > Reset Layout.
    ImGuiDockNode* node = ImGui::DockBuilderGetNode(dock_id);
    if (node != nullptr && node->IsSplitNode() && !reset_layout_) {
        return;
    }
    reset_layout_ = false;
    ImGui::DockBuilderRemoveNode(dock_id);
    ImGui::DockBuilderAddNode(dock_id, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dock_id, ImGui::GetMainViewport()->WorkSize);
    ImGuiID center = dock_id;
    ImGuiID left   = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, 0.18f, nullptr, &center);
    ImGuiID right  = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.26f, nullptr, &center);
    ImGuiID bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.28f, nullptr, &center);
    ImGuiID top    = ImGui::DockBuilderSplitNode(center, ImGuiDir_Up, 0.06f, nullptr, &center);
    ImGuiID right_bottom = ImGui::DockBuilderSplitNode(right, ImGuiDir_Down, 0.35f, nullptr, &right);
    // Room for two toolbar rows (the play controls wrap below the snap controls when narrow).
    const ImGuiStyle& st = ImGui::GetStyle();
    const f32 toolbar_h  = 2.0f * ImGui::GetFrameHeightWithSpacing() + 2.0f * st.WindowPadding.y;
    ImGui::DockBuilderSetNodeSize(top, ImVec2(ImGui::GetMainViewport()->WorkSize.x, toolbar_h));
    ImGui::DockBuilderDockWindow("Toolbar", top);
    ImGui::DockBuilderDockWindow("Viewport", center);
    ImGui::DockBuilderDockWindow("Hierarchy", left);
    ImGui::DockBuilderDockWindow("Inspector", right);
    ImGui::DockBuilderDockWindow("Material", right);
    ImGui::DockBuilderDockWindow("Engine", right_bottom);
    ImGui::DockBuilderDockWindow("Animation", right_bottom);
    ImGui::DockBuilderDockWindow("Assets", bottom);
    ImGui::DockBuilderDockWindow("Console", bottom);
    ImGui::DockBuilderFinish(dock_id);
}

void EditorApp::draw_menu_bar() {
    if (!ImGui::BeginMainMenuBar()) {
        return;
    }
    const bool editing = play_state_ == PlayState::Edit;
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("New Scene", "Ctrl+N", false, editing)) {
            new_scene();
        }
        if (ImGui::MenuItem("Open...", "Ctrl+O", false, editing)) {
            file_dialog_      = FileDialog::Open;
            file_dialog_path_ = scene_path_.empty() ? "scenes/untitled.aescene"
                                                    : scene_path_.lexically_relative(content_root()).generic_string();
        }
        if (ImGui::MenuItem("Save", "Ctrl+S", false, editing)) {
            if (scene_path_.empty()) {
                file_dialog_      = FileDialog::SaveAs;
                file_dialog_path_ = "scenes/untitled.aescene";
            } else {
                save_scene(scene_path_);
            }
        }
        if (ImGui::MenuItem("Save As...", "Ctrl+Shift+S", false, editing)) {
            file_dialog_      = FileDialog::SaveAs;
            file_dialog_path_ = scene_path_.empty() ? "scenes/untitled.aescene"
                                                    : scene_path_.lexically_relative(content_root()).generic_string();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Export Game...")) {
            open_export_dialog();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("New Project...")) {
            open_projects_window(true);
        }
        if (ImGui::MenuItem("Open Project...")) {
            open_projects_window(false);
        }
        if (ImGui::BeginMenu("Recent Projects", !recent_.entries().empty())) {
            int id = 0;
            for (const auto& m : recent_.entries()) {
                ImGui::PushID(id++);
                const bool current = m == options_.project_file;
                if (ImGui::MenuItem(m.stem().string().c_str(), nullptr, current, !current)) {
                    if (history_.dirty()) {
                        pending_switch_ = m;
                    } else {
                        switch_project(m);
                    }
                }
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("%s", m.generic_string().c_str());
                }
                ImGui::PopID();
            }
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Exit")) {
            request_exit(0);
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit")) {
        const std::string undo_label = "Undo " + history_.next_undo_label();
        const std::string redo_label = "Redo " + history_.next_redo_label();
        if (ImGui::MenuItem(undo_label.c_str(), "Ctrl+Z", false, editing && history_.can_undo())) {
            undo();
        }
        if (ImGui::MenuItem(redo_label.c_str(), "Ctrl+Y", false, editing && history_.can_redo())) {
            redo();
        }
        ImGui::Separator();
        const bool has_sel = selected() != kNullEntity;
        if (ImGui::MenuItem("Duplicate", "Ctrl+D", false, has_sel)) {
            duplicate_selection();
        }
        if (ImGui::MenuItem("Delete", "Del", false, has_sel)) {
            delete_selection();
        }
        if (ImGui::MenuItem("Focus", "F", false, has_sel)) {
            focus(selected());
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Select All", "Ctrl+A")) {
            std::vector<Entity> all;
            scene::for_each_in_hierarchy(world(), [&](Entity e) { all.push_back(e); });
            select_entities(all);
        }
        if (ImGui::MenuItem("Deselect", nullptr, false, has_sel)) {
            select(kNullEntity);
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Create Prefab from Selection...", nullptr, false, has_sel && editing)) {
            file_dialog_      = FileDialog::SavePrefab;
            file_dialog_path_ = "prefabs/" + world().get<NameComponent>(selected()).name + ".aeprefab";
        }
        const Entity primary = selected();
        const bool   instance = has_sel && world().has<PrefabInstanceComponent>(primary);
        if (ImGui::MenuItem("Revert to Prefab", nullptr, false, instance && editing)) {
            revert_prefab(primary);
        }
        if (ImGui::MenuItem("Apply to Prefab", nullptr, false, instance && editing)) {
            apply_prefab(primary);
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Create")) {
        const Entity parent = ImGui::GetIO().KeyShift ? selected() : kNullEntity;
        if (ImGui::MenuItem("Empty")) create_entity(CreateKind::Empty, parent);
        ImGui::Separator();
        if (ImGui::MenuItem("Cube")) create_entity(CreateKind::Cube, parent);
        if (ImGui::MenuItem("Sphere")) create_entity(CreateKind::Sphere, parent);
        if (ImGui::MenuItem("Plane")) create_entity(CreateKind::Plane, parent);
        if (ImGui::MenuItem("Capsule")) create_entity(CreateKind::Capsule, parent);
        if (ImGui::MenuItem("Terrain")) create_entity(CreateKind::Terrain);
        ImGui::Separator();
        if (ImGui::MenuItem("Directional Light")) create_entity(CreateKind::DirectionalLight, parent);
        if (ImGui::MenuItem("Point Light")) create_entity(CreateKind::PointLight, parent);
        if (ImGui::MenuItem("Spot Light")) create_entity(CreateKind::SpotLight, parent);
        if (ImGui::MenuItem("GI Volume")) create_entity(CreateKind::GIVolume, parent);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Real-time bounced light (global illumination) inside a box; scale it to fit the area");
        }
        if (ImGui::MenuItem("Reflection Probe")) create_entity(CreateKind::ReflectionProbe, parent);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Reflections for shiny surfaces inside a box, captured at its centre; scale it to fit the room");
        }
        if (ImGui::MenuItem("Post Processing")) create_entity(CreateKind::PostProcess, parent);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Auto exposure, fog, colour grading and depth of field for the scene");
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Camera")) create_entity(CreateKind::Camera, parent);
        if (ImGui::MenuItem("Particle Effect")) create_entity(CreateKind::ParticleEffect, parent);
        ImGui::TextDisabled("(hold Shift to create under the selection)");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View")) {
        ImGui::MenuItem("Assets", nullptr, &show_assets_);
        ImGui::MenuItem("Material", nullptr, &show_material_);
        ImGui::MenuItem("Visual Script", nullptr, &show_graph_, graph_editor_ != nullptr && graph_editor_->is_open());
        if (ImGui::BeginMenu("UI Scale")) {
            struct Choice { const char* label; f32 value; };
            for (const Choice c : { Choice{ "Auto (follows window size)", 0.0f }, Choice{ "100%", 1.0f }, Choice{ "125%", 1.25f },
                                    Choice{ "150%", 1.5f }, Choice{ "175%", 1.75f }, Choice{ "200%", 2.0f } }) {
                if (ImGui::MenuItem(c.label, nullptr, std::abs(ui_scale_setting_ - c.value) < 0.001f)) {
                    ui_scale_setting_ = c.value;
                    save_editor_prefs();
                }
            }
            ImGui::EndMenu();
        }
        ImGui::MenuItem("Animation", nullptr, &show_animation_);
        ImGui::MenuItem("Console", nullptr, &show_console_);
        ImGui::MenuItem("Engine stats", nullptr, &show_stats_);
        bool record_flicker = rhi::flicker_watch(device());
        if (ImGui::MenuItem("Record flicker", nullptr, &record_flicker)) {
            rhi::set_flicker_watch(device(), record_flicker);
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Watches every presented image and saves before / flash / after pictures\n"
                              "to the cache folder (flicker/) when the window flashes. See the Console.");
        }
        if (ImGui::MenuItem("Reset Layout")) {
            reset_layout_ = true;
            show_assets_ = show_material_ = show_animation_ = show_console_ = show_stats_ = true;
        }
        ImGui::Separator();
        ImGui::MenuItem("Game camera in play mode", nullptr, &use_game_camera_);
        ImGui::SliderFloat("Editor FOV", &fov_y_deg_, 20.0f, 110.0f, "%.0f deg");
        ImGui::SliderFloat("Fly speed", &fly_.move_speed, fly_.min_speed, 100.0f, "%.1f m/s", ImGuiSliderFlags_Logarithmic);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Help")) {
        if (ImGui::MenuItem("User Guide")) {
            if (auto r = runtime::open_document(paths::engine_root() / "docs" / "USER_GUIDE.md"); !r) {
                AE_LOG_ERROR("Editor", "user guide: {}", r.error().message);
            }
        }
        if (ImGui::MenuItem("Crash Reports Folder")) {
            const auto dir = crash::default_directory();
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            if (auto r = runtime::open_folder(dir); !r) {
                AE_LOG_ERROR("Editor", "crash reports: {}", r.error().message);
            }
        }
        ImGui::EndMenu();
    }
    // Scene name + dirty marker on the right.
    const std::string title = (scene_path_.empty() ? std::string("untitled") : scene_path_.filename().string()) +
                              (history_.dirty() ? " *" : "");
    ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::CalcTextSize(title.c_str()).x - 16.0f);
    ImGui::TextDisabled("%s", title.c_str());
    ImGui::EndMainMenuBar();
}

void EditorApp::draw_toolbar() {
    ImGuiWindowClass wc;
    wc.DockNodeFlagsOverrideSet = ImGuiDockNodeFlags_NoTabBar;
    ImGui::SetNextWindowClass(&wc);
    ImGui::Begin("Toolbar", nullptr, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoTitleBar);

    auto toggle = [](const char* label, bool active) {
        if (active) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        }
        const bool pressed = ImGui::Button(label);
        if (active) {
            ImGui::PopStyleColor();
        }
        return pressed;
    };
    if (toggle("Move (W)", gizmo_operation_ == 0)) gizmo_operation_ = 0;
    ImGui::SameLine();
    if (toggle("Rotate (E)", gizmo_operation_ == 1)) gizmo_operation_ = 1;
    ImGui::SameLine();
    if (toggle("Scale (R)", gizmo_operation_ == 2)) gizmo_operation_ = 2;
    ImGui::SameLine();
    if (ImGui::Button(gizmo_local_ ? "Local" : "World")) gizmo_local_ = !gizmo_local_;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80.0f);
    int pivot = static_cast<int>(pivot_mode_);
    if (ImGui::Combo("##pivot", &pivot, "Center\0Primary\0")) {
        pivot_mode_ = static_cast<PivotMode>(pivot);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Group pivot: bounds centre of the selection, or the primary (last selected) entity");
    }
    // Grid + snapping (translate snap is absolute on the world grid; rotate / scale incremental).
    auto snap_field = [](const char* id, bool* on, f32* step, f32 speed, f32 lo, f32 hi, const char* fmt, const char* tip) {
        ImGui::SameLine();
        ImGui::Checkbox(id, on);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tip);
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(58.0f);
        ImGui::PushID(id);
        ImGui::DragFloat("##step", step, speed, lo, hi, fmt, ImGuiSliderFlags_AlwaysClamp);
        ImGui::PopID();
    };
    ImGui::SameLine();
    ImGui::Checkbox("Grid", &snap_.show_grid);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(58.0f);
    ImGui::DragFloat("##grid", &snap_.grid_spacing, 0.05f, 0.05f, 100.0f, "%.2fm", ImGuiSliderFlags_AlwaysClamp);
    snap_field("Snap T", &snap_.translate, &snap_.translate_step, 0.01f, 0.01f, 100.0f, "%.2fm", "Translation snap (world grid)");
    snap_field("Snap R", &snap_.rotate, &snap_.rotate_step, 0.5f, 0.5f, 180.0f, "%.0f deg", "Rotation snap increment");
    snap_field("Snap S", &snap_.scale, &snap_.scale_step, 0.01f, 0.01f, 10.0f, "%.2f", "Scale snap increment");

    // Play controls, centred.
    const f32 controls_width = 230.0f;
    // Never overlap the snap controls: GetCursorPosX() is already on the next line here, so measure
    // the right edge of the last item instead.
    const f32 after_snaps = ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + 20.0f;
    const f32 centred     = (ImGui::GetWindowWidth() - controls_width) * 0.5f;
    if (after_snaps + controls_width <= ImGui::GetWindowWidth()) {
        ImGui::SameLine(std::max(after_snaps, centred));
    } else { // too narrow: wrap to a second row, centred
        ImGui::SetCursorPosX(std::max(ImGui::GetStyle().WindowPadding.x, centred));
    }
    const bool editing = play_state_ == PlayState::Edit;
    if (editing) {
        if (ImGui::Button("  Play  ")) play();
    } else {
        if (ImGui::Button("  Stop  ")) stop();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(editing);
    if (ImGui::Button(play_state_ == PlayState::Paused ? "Resume" : "Pause")) toggle_pause();
    ImGui::SameLine();
    if (ImGui::Button("Step")) step();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextColored(editing ? ImVec4(0.6f, 0.6f, 0.6f, 1) : ImVec4(0.3f, 0.9f, 0.4f, 1), "%s",
                       editing ? "Editing" : (play_state_ == PlayState::Paused ? "Paused" : "Playing"));
    ImGui::End();
}

void EditorApp::handle_shortcuts() {
    if (export_ && export_->visible()) {
        return; // the modal owns the keyboard
    }
    const ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput) {
        return;
    }
    const bool ctrl    = io.KeyCtrl;
    const bool editing = play_state_ == PlayState::Edit;
    // The game has the mouse: its keys are not editor shortcuts, except Stop.
    if (window().cursor_mode() == CursorMode::Captured) {
        if (ctrl && ImGui::IsKeyPressed(ImGuiKey_P, false)) {
            editing ? play() : stop();
        }
        return;
    }
    // The visual script window has its own Ctrl+Z / C / V / D, Del and F; only play/stop is shared.
    if (show_graph_ && graph_editor_ && graph_editor_->has_focus()) {
        if (ctrl && ImGui::IsKeyPressed(ImGuiKey_P, false)) {
            editing ? play() : stop();
        }
        return;
    }
    if (ctrl && ImGui::IsKeyPressed(ImGuiKey_Z, false) && editing) {
        io.KeyShift ? redo() : undo();
    }
    if (ctrl && ImGui::IsKeyPressed(ImGuiKey_Y, false) && editing) {
        redo();
    }
    if (ctrl && ImGui::IsKeyPressed(ImGuiKey_S, false) && editing) {
        if (scene_path_.empty() || io.KeyShift) {
            file_dialog_      = FileDialog::SaveAs;
            file_dialog_path_ = "scenes/untitled.aescene";
        } else {
            save_scene(scene_path_);
        }
    }
    if (ctrl && ImGui::IsKeyPressed(ImGuiKey_N, false) && editing) {
        new_scene();
    }
    if (ctrl && ImGui::IsKeyPressed(ImGuiKey_O, false) && editing) {
        file_dialog_      = FileDialog::Open;
        file_dialog_path_ = "scenes/untitled.aescene";
    }
    if (ctrl && ImGui::IsKeyPressed(ImGuiKey_D, false) && selected() != kNullEntity) {
        duplicate_selection();
    }
    if (ctrl && ImGui::IsKeyPressed(ImGuiKey_A, false)) {
        std::vector<Entity> all;
        scene::for_each_in_hierarchy(world(), [&](Entity e) { all.push_back(e); });
        select_entities(all);
    }
    if (ctrl && ImGui::IsKeyPressed(ImGuiKey_P, false)) {
        editing ? play() : stop();
    }
    if (!ctrl && !looking_) {
        if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) && selected() != kNullEntity) {
            delete_selection();
        }
        if (ImGui::IsKeyPressed(ImGuiKey_F, false) && selected() != kNullEntity) {
            focus(selected());
        }
        if (ImGui::IsKeyPressed(ImGuiKey_W, false)) gizmo_operation_ = 0;
        if (ImGui::IsKeyPressed(ImGuiKey_E, false)) gizmo_operation_ = 1;
        if (ImGui::IsKeyPressed(ImGuiKey_R, false)) gizmo_operation_ = 2;
    }
}

void EditorApp::draw_file_dialog() {
    if (file_dialog_ == FileDialog::None) {
        return;
    }
    const bool  prefab = file_dialog_ == FileDialog::SavePrefab;
    const char* title  = file_dialog_ == FileDialog::Open ? "Open Scene" : prefab ? "Create Prefab" : "Save Scene As";
    if (!ImGui::IsPopupOpen(title)) {
        ImGui::OpenPopup(title);
    }
    if (ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("Path relative to %s", content_root().generic_string().c_str());
        char buf[512] = {};
        std::snprintf(buf, sizeof(buf), "%s", file_dialog_path_.c_str());
        ImGui::SetNextItemWidth(420.0f);
        if (ImGui::IsWindowAppearing()) {
            ImGui::SetKeyboardFocusHere();
        }
        const bool enter = ImGui::InputText("##path", buf, sizeof(buf), ImGuiInputTextFlags_EnterReturnsTrue);
        file_dialog_path_ = buf;
        if (ImGui::Button(file_dialog_ == FileDialog::Open ? "Open" : prefab ? "Create" : "Save") || enter) {
            std::filesystem::path p = file_dialog_path_;
            if (p.extension().empty()) {
                p += prefab ? std::string(kPrefabExtension) : std::string(".aescene");
            }
            const bool ok = file_dialog_ == FileDialog::Open ? open_scene(p) : prefab ? create_prefab(p) : save_scene(p);
            if (ok) {
                file_dialog_ = FileDialog::None;
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            file_dialog_ = FileDialog::None;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

} // namespace aether::editor
