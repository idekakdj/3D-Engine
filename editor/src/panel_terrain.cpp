// panel_terrain.cpp — Create > Terrain, the Terrain inspector section (brushes, generator, layers)
// and the brush in the viewport. Each stroke is one undo step holding only the changed tiles.
#include "editor_app.h"
#include "terrain_tool.h"

#include "aether/core/log.h"
#include "aether/editor/picking.h"
#include "aether/gameplay/procedural_mesh.h"
#include "aether/scene/hierarchy_utils.h"
#include "aether/gameplay/components.h"
#include "aether/gameplay/terrain_render.h"
#include "aether/gameplay/terrain_scene.h"
#include "aether/scene/components.h"
#include "aether/scene/id.h"
#include "aether/scene/transform_utils.h"
#include "aether/scene/visibility.h"
#include "aether/scene/world.h"

#include <imgui.h>
#include <stb_image.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <fstream>

namespace aether::editor {

namespace {

constexpr const char* kLayerNames[] = { "Grass", "Rock", "Dirt", "Sand" };

// Loads an image of the project and shrinks it to the size stored in terrain files.
gameplay::TerrainImage load_layer_image(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    const std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    int w = 0, h = 0, n = 0;
    if (bytes.empty()) {
        return {};
    }
    stbi_uc* pixels = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()),
                                            static_cast<int>(bytes.size()), &w, &h, &n, 3);
    if (pixels == nullptr) {
        return {};
    }
    constexpr u32          size = gameplay::kTerrainImageSize;
    gameplay::TerrainImage out(static_cast<usize>(size) * size * 3);
    for (u32 y = 0; y < size; ++y) {
        for (u32 x = 0; x < size; ++x) { // box filter over the source texels of this texel
            const u32 x0 = x * static_cast<u32>(w) / size, x1 = std::max(x0 + 1, (x + 1) * static_cast<u32>(w) / size);
            const u32 y0 = y * static_cast<u32>(h) / size, y1 = std::max(y0 + 1, (y + 1) * static_cast<u32>(h) / size);
            u32       sum[3] = {};
            for (u32 sy = y0; sy < y1; ++sy) {
                for (u32 sx = x0; sx < x1; ++sx) {
                    for (u32 c = 0; c < 3; ++c) {
                        sum[c] += pixels[(static_cast<usize>(sy) * static_cast<u32>(w) + sx) * 3 + c];
                    }
                }
            }
            for (u32 c = 0; c < 3; ++c) {
                out[(static_cast<usize>(y) * size + x) * 3 + c] = static_cast<u8>(sum[c] / ((x1 - x0) * (y1 - y0)));
            }
        }
    }
    stbi_image_free(pixels);
    return out;
}

} // namespace

void EditorApp::create_terrain_data(Entity e) {
    World& w = world();
    // A file of its own: never overwrite another terrain's data.
    gameplay::TerrainLibrary& lib = gameplay::terrain_library();
    std::string               rel = "terrain/terrain.aeterrain";
    std::error_code           ec;
    for (int i = 2; std::filesystem::exists(lib.file_of(rel), ec); ++i) {
        rel = std::format("terrain/terrain_{}.aeterrain", i);
    }
    gameplay::TerrainComponent c;
    c.data    = rel;
    auto data = std::make_shared<gameplay::TerrainData>(c.resolution);
    // A few dirt patches so that a new terrain does not look like a billiard table.
    for (u32 z = 0; z < data->samples(); ++z) {
        for (u32 x = 0; x < data->samples(); ++x) {
            const f32 n = gameplay::terrain_fbm(static_cast<f32>(x) / 28.0f, static_cast<f32>(z) / 28.0f, 41u, 4);
            const u8  dirt = static_cast<u8>(std::clamp((n - 0.18f) * 3.0f, 0.0f, 0.85f) * 255.0f);
            data->set_weights(x, z, { static_cast<u8>(255 - dirt), 0, dirt, 0 });
        }
    }
    data->commit();
    if (auto r = data->save(lib.file_of(rel)); !r) {
        AE_LOG_ERROR("Editor", "cannot create the terrain data: {}", r.error().message);
        data->set_unsaved(true); // saved with the scene
    }
    lib.put(rel, data);
    w.add<gameplay::TerrainComponent>(e, c);
    scene::set_local_position(w, e, Vec3(0.0f, -0.02f, 0.0f));
    // The new-scene ground plane would cover whatever is dug into the terrain.
    const Entity ground = scene::find_by_name(w, "Ground");
    if (ground != kNullEntity && w.has<MeshRendererComponent>(ground) &&
        w.get<MeshRendererComponent>(ground).mesh == gameplay::builtin_mesh_id(gameplay::BuiltinMesh::Plane)) {
        scene::set_visible(w, ground, false);
        AE_LOG_INFO("Editor", "hid the 'Ground' plane (the terrain replaces it)");
    }
    AE_LOG_INFO("Editor", "created terrain data {}", rel);
}

void EditorApp::terrain_stroke_step(Entity e, f32 x, f32 z, f32 seconds, bool invert) {
    if (play_state_ != PlayState::Edit) {
        return;
    }
    const auto t = gameplay::terrain_of(world(), e);
    if (!t) {
        return;
    }
    TerrainTool& tool = *terrain_tool_;
    if (tool.stroke && tool.stroke->data() != t->data) {
        finish_terrain_stroke();
    }
    if (!tool.stroke) {
        tool.stroke         = std::make_unique<gameplay::TerrainStroke>(t->data);
        tool.flatten_picked = false;
    }
    const f32 lx = x - t->origin.x, lz = z - t->origin.z;
    if (tool.brush.mode == gameplay::TerrainBrushMode::Flatten && tool.flatten_pick && !tool.flatten_picked) {
        tool.brush.flatten_height = gameplay::terrain_height_at(*t->data, t->params, lx, lz);
        tool.flatten_picked       = true;
    }
    gameplay::TerrainBrush brush = tool.brush;
    brush.invert                 = invert;
    const auto start             = std::chrono::steady_clock::now();
    tool.stroke->apply(t->params, brush, lx, lz, std::min(seconds, 0.05f));
    tool.last_step_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - start).count();
}

void EditorApp::finish_terrain_stroke() {
    if (!terrain_tool_ || !terrain_tool_->stroke) {
        return;
    }
    const std::shared_ptr<gameplay::TerrainData> data = terrain_tool_->stroke->data();
    auto edit = std::make_shared<const gameplay::TerrainEdit>(terrain_tool_->stroke->finish());
    terrain_tool_->stroke.reset();
    if (edit->empty()) {
        return;
    }
    history_.record_action(
        "Sculpt terrain", [data, edit] { gameplay::apply_terrain_edit(*data, *edit, false); },
        [data, edit] { gameplay::apply_terrain_edit(*data, *edit, true); });
}

bool EditorApp::draw_terrain_brush(const Vec2& mouse, bool game_view) {
    TerrainTool& tool = *terrain_tool_;
    if (!tool.active) {
        return false;
    }
    const Entity e = scene::find_by_uuid(world(), tool.target);
    // The tool belongs to the selected terrain and only works while editing.
    if (play_state_ != PlayState::Edit || game_view || e == kNullEntity || e != selected() ||
        (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !ImGui::GetIO().WantTextInput)) {
        finish_terrain_stroke();
        tool.active = false;
        return false;
    }
    const auto t = gameplay::terrain_of(world(), e);
    if (!t) {
        return false;
    }
    const ImGuiIO& io = ImGui::GetIO();
    const Vec2     uv = (mouse - viewport_min_) / viewport_size_;
    const Ray      ray = make_pick_ray(view_matrix(), projection_matrix(), uv);
    const auto     hit = gameplay::terrain_raycast(*t->data, t->params, ray.origin - t->origin, ray.direction);
    const bool     over = viewport_hovered_ && hit.has_value() && !looking_;
    Vec3           point(0.0f);
    if (hit) {
        point = ray.origin + glm::normalize(ray.direction) * *hit;
    }

    if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        terrain_stroke_step(e, point.x, point.z, io.DeltaTime, io.KeyShift);
    } else if (tool.stroke && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        if (hit) {
            terrain_stroke_step(e, point.x, point.z, io.DeltaTime, io.KeyShift);
        }
    } else if (tool.stroke) {
        finish_terrain_stroke();
    }

    if (over) { // the circle cursor, draped over the surface
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const Mat4  view_proj = projection_matrix() * view_matrix();
        dl->PushClipRect(ImVec2(viewport_min_.x, viewport_min_.y),
                         ImVec2(viewport_min_.x + viewport_size_.x, viewport_min_.y + viewport_size_.y), true);
        auto ring = [&](f32 radius, ImU32 color, f32 thickness) {
            constexpr int kSegments = 96;
            ImVec2        prev{};
            bool          has_prev = false;
            for (int i = 0; i <= kSegments; ++i) {
                const f32  a = static_cast<f32>(i) / kSegments * 2.0f * kPi;
                const f32  x = point.x + std::cos(a) * radius, z = point.z + std::sin(a) * radius;
                const bool inside = gameplay::terrain_contains(t->params, x - t->origin.x, z - t->origin.z);
                const Vec4 clip = view_proj * Vec4(x, t->height_at(x, z) + 0.1f, z, 1.0f);
                if (!inside || clip.w <= 0.01f) {
                    has_prev = false;
                    continue;
                }
                const ImVec2 s(viewport_min_.x + (clip.x / clip.w * 0.5f + 0.5f) * viewport_size_.x,
                               viewport_min_.y + (clip.y / clip.w * 0.5f + 0.5f) * viewport_size_.y);
                if (has_prev) {
                    dl->AddLine(prev, s, color, thickness);
                }
                prev     = s;
                has_prev = true;
            }
        };
        const bool lowering = io.KeyShift;
        ring(tool.brush.radius, IM_COL32(0, 0, 0, 140), 4.0f);
        ring(tool.brush.radius, lowering ? IM_COL32(255, 150, 60, 255) : IM_COL32(255, 255, 255, 255), 2.0f);
        ring(tool.brush.radius * (1.0f - tool.brush.falloff), IM_COL32(255, 255, 255, 120), 1.0f);
        ring(std::max(0.2f, tool.brush.radius * 0.03f), IM_COL32(255, 255, 255, 220), 2.0f);
        dl->PopClipRect();
    }
    return true;
}

void EditorApp::draw_terrain_inspector(Entity e) {
    World& w = world();
    auto&  c = w.get<gameplay::TerrainComponent>(e);
    if (!ImGui::CollapsingHeader("Terrain", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    TerrainTool&                                 tool = *terrain_tool_;
    const std::shared_ptr<gameplay::TerrainData> data = gameplay::terrain_library().get(c.data);
    ImGui::TextDisabled("%s", c.data.c_str());
    if (!data) {
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), "The data file is missing or damaged.");
        return;
    }
    const bool editing = play_state_ == PlayState::Edit;
    const u64  uuid    = scene::uuid_of(w, e);

    // ---- brushes ----
    ImGui::BeginDisabled(!editing);
    ImGui::SeparatorText("Sculpt and paint");
    static constexpr const char* kModes[] = { "Raise", "Lower", "Smooth", "Flatten", "Hills", "Paint" };
    const f32 width = (ImGui::GetContentRegionAvail().x - 2.0f * ImGui::GetStyle().ItemSpacing.x) / 3.0f;
    for (int i = 0; i < 6; ++i) {
        const auto mode = static_cast<gameplay::TerrainBrushMode>(i);
        const bool on   = tool.active && tool.target == uuid && tool.brush.mode == mode;
        if (i % 3 != 0) {
            ImGui::SameLine();
        }
        if (on) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        }
        if (ImGui::Button(kModes[i], ImVec2(width, 0))) {
            finish_terrain_stroke();
            tool.active     = !on; // pressing the active brush again puts it away
            tool.target     = uuid;
            tool.brush.mode = mode;
        }
        if (on) {
            ImGui::PopStyleColor();
        }
    }
    ImGui::SliderFloat("Radius", &tool.brush.radius, 1.0f, 100.0f, "%.1f m", ImGuiSliderFlags_Logarithmic);
    ImGui::SliderFloat("Strength", &tool.brush.strength, 0.02f, 1.0f);
    ImGui::SliderFloat("Falloff", &tool.brush.falloff, 0.0f, 1.0f);
    if (tool.brush.mode == gameplay::TerrainBrushMode::Flatten) {
        ImGui::Checkbox("Height from first click", &tool.flatten_pick);
        ImGui::BeginDisabled(tool.flatten_pick);
        ImGui::DragFloat("Height", &tool.brush.flatten_height, 0.1f, -c.max_height * 0.25f, c.max_height * 0.75f, "%.1f m");
        ImGui::EndDisabled();
    }
    if (tool.brush.mode == gameplay::TerrainBrushMode::Paint) {
        for (u32 l = 0; l < gameplay::kTerrainLayers; ++l) {
            const Vec3& col = c.layers[l].color;
            ImGui::PushID(static_cast<int>(l));
            ImGui::ColorButton("##swatch", ImVec4(col.r, col.g, col.b, 1.0f), ImGuiColorEditFlags_NoTooltip);
            ImGui::SameLine();
            if (ImGui::RadioButton(kLayerNames[l], tool.brush.layer == l)) {
                tool.brush.layer = l;
            }
            ImGui::PopID();
        }
    }
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("Pick a brush, then drag on the terrain. Shift inverts, Esc stops.");
    ImGui::PopStyleColor();
    if (tool.stroke) {
        ImGui::Text("brush step %.2f ms", tool.last_step_ms);
    }

    // ---- generator ----
    if (ImGui::TreeNode("Generate hills")) {
        ImGui::SliderFloat("Hill height", &tool.hill_height, 1.0f, c.max_height * 0.7f, "%.0f m");
        ImGui::SliderFloat("Hill spacing", &tool.hill_spacing, 10.0f, 250.0f, "%.0f m");
        ImGui::InputInt("Seed", &tool.hill_seed);
        if (ImGui::Button("Replace the heights with hills")) {
            finish_terrain_stroke();
            gameplay::TerrainStroke stroke(data);
            const i32 last = static_cast<i32>(data->samples()) - 1;
            stroke.remember(gameplay::TerrainRect{ 0, 0, last, last });
            gameplay::generate_terrain_hills(*data, gameplay::shape_params(c), static_cast<u32>(tool.hill_seed),
                                             tool.hill_height, tool.hill_spacing);
            auto edit = std::make_shared<const gameplay::TerrainEdit>(stroke.finish());
            history_.record_action(
                "Generate hills", [data, edit] { gameplay::apply_terrain_edit(*data, *edit, false); },
                [data, edit] { gameplay::apply_terrain_edit(*data, *edit, true); });
            ++tool.hill_seed;
        }
        ImGui::TreePop();
    }

    // ---- settings (component fields: ordinary undo steps) ----
    auto track = [this](bool changed) {
        if (changed) {
            begin_edit("Terrain");
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            defer_end();
        }
    };
    if (ImGui::TreeNode("Size")) {
        track(ImGui::DragFloat("Size (m)", &c.size, 1.0f, 16.0f, gameplay::kTerrainMaxSize, "%.0f"));
        track(ImGui::DragFloat("Max height (m)", &c.max_height, 0.5f, 4.0f, 500.0f, "%.0f"));
        const std::string current = std::format("{0} x {0}", data->samples());
        if (ImGui::BeginCombo("Resolution", current.c_str())) {
            for (u32 n = 129; n <= gameplay::kTerrainMaxSamples; n = (n - 1) * 2 + 1) {
                if (ImGui::Selectable(std::format("{0} x {0}", n).c_str(), n == data->samples()) && n != data->samples()) {
                    finish_terrain_stroke();
                    auto next = gameplay::resample_terrain(*data, n);
                    gameplay::terrain_library().put(c.data, next);
                    c.resolution = n;
                    const std::string path = c.data;
                    history_.record_action(
                        "Terrain resolution",
                        [this, path, data, uuid] {
                            data->set_unsaved(true);
                            gameplay::terrain_library().put(path, data);
                            if (const Entity x = scene::find_by_uuid(world(), uuid); x != kNullEntity) {
                                world().get<gameplay::TerrainComponent>(x).resolution = data->samples();
                                history_.mark_clean(world());
                            }
                        },
                        [this, path, next, uuid] {
                            next->set_unsaved(true);
                            gameplay::terrain_library().put(path, next);
                            if (const Entity x = scene::find_by_uuid(world(), uuid); x != kNullEntity) {
                                world().get<gameplay::TerrainComponent>(x).resolution = next->samples();
                                history_.mark_clean(world());
                            }
                        });
                    history_.mark_clean(world()); // the new resolution is part of the baseline
                }
            }
            ImGui::EndCombo();
        }
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Layers")) {
        for (u32 l = 0; l < gameplay::kTerrainLayers; ++l) {
            gameplay::TerrainLayer& layer = c.layers[l];
            ImGui::PushID(static_cast<int>(l));
            ImGui::SeparatorText(kLayerNames[l]);
            track(ImGui::ColorEdit3("Colour", &layer.color.x));
            track(ImGui::DragFloat("Tiling (m)", &layer.tiling, 0.1f, 0.5f, 100.0f, "%.1f"));
            track(ImGui::SliderFloat("Roughness", &layer.roughness, 0.05f, 1.0f));
            // Texture: drop an image from the asset browser. A small copy is stored in the data file.
            auto set_image = [&](gameplay::TerrainImage image) {
                auto before = std::make_shared<const gameplay::TerrainImage>(data->images()[l]);
                auto after  = std::make_shared<const gameplay::TerrainImage>(std::move(image));
                auto apply  = [data, l](const gameplay::TerrainImage& img) {
                    data->images()[l] = img;
                    const i32 last    = static_cast<i32>(data->samples()) - 1;
                    data->mark_dirty(gameplay::TerrainRect{ 0, 0, last, last }, false);
                    data->commit();
                };
                apply(*after);
                history_.record_action(
                    "Terrain texture", [apply, before] { apply(*before); }, [apply, after] { apply(*after); });
            };
            const bool textured = !data->images()[l].empty();
            ImGui::Button(textured ? "Texture set (drop to replace)" : "Drop an image here", ImVec2(-1, 0));
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("AE_ASSET_PATH")) {
                    const std::filesystem::path file = content_root() / static_cast<const char*>(p->Data);
                    gameplay::TerrainImage      image = load_layer_image(file);
                    if (image.empty()) {
                        AE_LOG_WARN("Editor", "not an image: {}", file.generic_string());
                    } else {
                        set_image(std::move(image));
                        layer.color = Vec3(1.0f);
                        defer_commit("Terrain texture tint");
                    }
                }
                ImGui::EndDragDropTarget();
            }
            if (textured && ImGui::SmallButton("Remove texture")) {
                set_image({});
            }
            ImGui::PopID();
        }
        ImGui::Separator();
        if (ImGui::Checkbox("Rock on steep slopes", &c.auto_rock)) {
            defer_commit("Terrain");
        }
        if (c.auto_rock) {
            track(ImGui::SliderFloat("Slope angle", &c.rock_angle_deg, 10.0f, 70.0f, "%.0f deg"));
        }
        if (ImGui::Checkbox("Cast shadows", &c.cast_shadows)) {
            defer_commit("Terrain");
        }
        ImGui::TreePop();
    }
    ImGui::EndDisabled();
}

} // namespace aether::editor
