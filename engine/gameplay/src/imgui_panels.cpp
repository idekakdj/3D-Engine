// imgui_panels.cpp — the engine statistics panel (debug_ui.h).
#include "aether/gameplay/debug_ui.h"

#include "aether/core/profiler.h"
#include "aether/gameplay/animation_bridge.h"
#include "aether/gameplay/application.h"
#include "aether/gameplay/asset_hot_reload.h"
#include "aether/gameplay/render_bridge.h"
#include "aether/physics/physics_subsystem.h"
#include "aether/renderer/renderer.h"
#include "aether/rhi/device.h"
#include "aether/rhi/device_ext.h"
#include "aether/scene/world.h"

#if AE_WITH_ANIMATION
#    include "aether/animation/animation_subsystem.h"
#endif
#if AE_WITH_SCRIPTING
#    include "aether/scripting/scripting_subsystem.h"
#endif

#include <imgui.h>

#include <algorithm>
#include <format>
#include <string>

namespace aether::gameplay {

namespace {

// Name, smoothed milliseconds and a bar relative to `scale_ms`, one row per zone.
void profile_table(const char* id, std::span<const profile::Row> rows, f64 scale_ms) {
    if (!ImGui::BeginTable(id, 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        return;
    }
    ImGui::TableSetupColumn("zone", ImGuiTableColumnFlags_WidthStretch, 3.0f);
    ImGui::TableSetupColumn("ms", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    ImGui::TableSetupColumn("share", ImGuiTableColumnFlags_WidthStretch, 2.0f);
    for (const profile::Row& r : rows) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::Text("%*s%s", static_cast<int>(r.depth) * 2, "", r.name.c_str());
        ImGui::TableNextColumn();
        ImGui::Text("%.3f", r.ms);
        ImGui::TableNextColumn();
        const f32 share = scale_ms > 0.0 ? static_cast<f32>(std::min(r.ms / scale_ms, 1.0)) : 0.0f;
        ImGui::ProgressBar(share, ImVec2(-1.0f, ImGui::GetTextLineHeight()), "");
    }
    ImGui::EndTable();
}

void profiler_section(Application& app) {
    static profile::ProfileSmoother cpu, gpu;
    static f64                      gpu_frame_ms = 0.0;
    cpu.add(profile::last_frame());
    const std::vector<profile::Row> zones = rhi::gpu_zones(app.device());
    gpu.add(zones);
    gpu_frame_ms += (app.device().last_frame_stats().gpu_time_ms - gpu_frame_ms) * 0.05;
    if (!ImGui::CollapsingHeader("Profiler")) {
        return;
    }
    const f64 cpu_total = profile::top_level_ms(cpu.rows());
    const f64 gpu_sum   = profile::top_level_ms(gpu.rows());
    const std::string summary =
        std::format("GPU passes {:.3f} ms of {:.3f} ms frame", gpu_sum, gpu_frame_ms);
    if (ImGui::Button("Copy")) {
        const std::string text = profile::format_profile("CPU (main thread, smoothed)", cpu.rows()) +
                                 std::format("  total {:.3f} ms\n", cpu_total) +
                                 profile::format_profile("GPU (smoothed)", gpu.rows()) + "  " + summary + "\n";
        ImGui::SetClipboardText(text.c_str());
    }
    ImGui::SameLine();
    ImGui::TextUnformatted(summary.c_str());
    ImGui::Text("CPU %.3f ms", cpu_total);
    profile_table("cpu zones", cpu.rows(), cpu_total);
    ImGui::Text("GPU %.3f ms", gpu_frame_ms);
    profile_table("gpu zones", gpu.rows(), gpu_frame_ms);
}

} // namespace

void draw_engine_stats(Application& app, bool* open) {
    ImGui::SetNextWindowPos(ImVec2(12, 12), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(340, 0), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Engine", open)) {
        ImGui::End();
        return;
    }
    const FrameTime& t = app.time();
    ImGui::Text("%.1f FPS  (%.2f ms)  frame %llu", static_cast<f64>(t.fps_smoothed),
                t.fps_smoothed > 0.0f ? 1000.0 / static_cast<f64>(t.fps_smoothed) : 0.0,
                static_cast<unsigned long long>(t.frame_index));

    // ---- simulation controls ----
    bool playing = app.simulation_enabled();
    if (ImGui::Button(playing ? "Pause" : "Play")) {
        app.set_simulation_enabled(!playing);
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(playing);
    if (ImGui::Button("Step")) {
        app.step_simulation_once();
    }
    ImGui::EndDisabled();

    profiler_section(app);

    // ---- rendering ----
    if (ImGui::CollapsingHeader("Rendering", ImGuiTreeNodeFlags_DefaultOpen)) {
        const renderer::RendererStats& rs = app.renderer().stats();
        const rhi::FrameStats          fs = app.device().last_frame_stats();
        ImGui::Text("GPU %.2f ms   CPU record %.2f ms", fs.gpu_time_ms, rs.cpu_record_ms);
        ImGui::Text("instances %u / %u visible, %u draws, %u lights", rs.instances_visible, rs.instances_submitted,
                    rs.draw_calls, rs.lights);
        ImGui::Text("triangles %u (%u without LOD), shadow maps: spot %u, point %u", rs.triangles,
                    std::max(rs.triangles_full, rs.triangles), rs.spot_shadow_maps,
                    rs.point_shadow_maps);
        renderer::RendererSettings& settings = app.renderer().settings();
        ImGui::Checkbox("Shadows", &settings.shadows);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Cascaded sun (directional) shadows");
        }
        ImGui::SameLine();
        ImGui::Checkbox("Spot shadows", &settings.spot_shadows);
        ImGui::Checkbox("Point shadows", &settings.point_shadows);
        ImGui::SameLine();
        ImGui::Checkbox("SSAO", &settings.ssao);
        ImGui::SameLine();
        ImGui::Checkbox("Bloom", &settings.bloom);
        ImGui::SameLine();
        ImGui::Checkbox("TAA", &settings.taa);
        ImGui::Checkbox("Debug lines", &settings.draw_debug_lines);
        // ADR-0016: dynamic GI (needs a GI Volume in the scene).
        ImGui::Checkbox("Global illumination", &settings.gi);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Bounced light inside GI Volumes (Create > GI Volume)");
        }
        if (settings.gi) {
            int per_frame = static_cast<int>(settings.gi_probes_per_frame);
            ImGui::SetNextItemWidth(120.0f);
            if (ImGui::SliderInt("probes / frame", &per_frame, 1, 64)) {
                settings.gi_probes_per_frame = static_cast<u32>(per_frame);
            }
            ImGui::SameLine();
            ImGui::TextDisabled("%u probes, %u volumes", rs.gi_probes, rs.gi_volumes);
            ImGui::Checkbox("probe visibility", &settings.gi_visibility);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Probes hidden behind a wall no longer light a surface (less light leaking)");
            }
        }
        // ADR-0017: reflection probes (Create > Reflection Probe).
        ImGui::Checkbox("Reflection probes", &settings.reflection_probes);
        if (settings.reflection_probes) {
            ImGui::SameLine();
            ImGui::Checkbox("real-time", &settings.reflection_realtime);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Re-capture one probe every frame so moving objects appear in reflections");
            }
            ImGui::SameLine();
            ImGui::TextDisabled("%u probes", rs.reflection_probes);
        }
        ImGui::Checkbox("Screen-space reflections", &settings.ssr);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Glossy surfaces reflect what is on screen; probe / sky where a ray misses");
        }
        if (settings.ssr) {
            ImGui::SetNextItemWidth(120.0f);
            ImGui::SliderFloat("max roughness", &settings.ssr_max_roughness, 0.05f, 1.0f, "%.2f");
        }
        static const char* kViews[] = { "Lit",      "Albedo",           "Normals",         "Roughness",
                                        "Metallic", "Ambient occlusion", "Emissive",        "Light complexity",
                                        "Shadow cascades", "Overdraw",   "Global illumination", "Reflections",
                                        "Level of detail" };
        int view = static_cast<int>(settings.debug_view);
        ImGui::SetNextItemWidth(180.0f);
        if (ImGui::Combo("View", &view, kViews, IM_ARRAYSIZE(kViews))) {
            settings.debug_view = static_cast<renderer::DebugView>(view);
        }
        if (auto* bridge = app.find_subsystem<RenderBridgeSubsystem>(); bridge != nullptr && bridge->cache() != nullptr) {
            const RenderCacheStats cs = bridge->cache()->stats();
            ImGui::Text("assets: %zu meshes, %zu materials, %zu textures", cs.meshes, cs.materials, cs.textures);
            ImGui::Text("        %zu pending, %zu failed, %zu reloads", cs.pending, cs.failed, cs.reloads);
        }
        if (auto* hot = app.find_subsystem<AssetHotReloadSubsystem>()) {
            if (ImGui::Button("Reload shaders (F5)")) {
                hot->request_shader_reload();
            }
        }
    }

    // ---- simulation ----
    if (ImGui::CollapsingHeader("World", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::Text("entities %zu", app.world().entity_count());
        if (auto* phys = app.find_subsystem<physics::PhysicsSubsystem>()) {
            if (const physics::PhysicsWorld* pw = phys->physics_world()) {
                ImGui::Text("physics: %zu bodies (%zu active), %zu characters, %zu constraints", pw->body_count(),
                            pw->active_body_count(), pw->character_count(), pw->constraint_count());
            }
            bool draw = phys->debug_draw() != physics::DebugDrawFlags::None;
            if (ImGui::Checkbox("Physics debug draw", &draw)) {
                phys->set_debug_draw(draw ? physics::DebugDrawFlags::Default : physics::DebugDrawFlags::None);
            }
        }
#if AE_WITH_ANIMATION
        if (auto* anim = app.find_subsystem<animation::AnimationSubsystem>()) {
            ImGui::Text("animation: %u animators", anim->animated_count());
        }
#endif
#if AE_WITH_SCRIPTING
        if (auto* scripts = app.find_subsystem<scripting::ScriptingSubsystem>(); scripts != nullptr && scripts->vm()) {
            const scripting::ScriptVM& vm = *scripts->vm();
            ImGui::Text("scripts: %zu instances, %llu errors, %.1f MB Lua", vm.instance_count(),
                        static_cast<unsigned long long>(vm.error_count()),
                        static_cast<f64>(vm.memory_used()) / (1024.0 * 1024.0));
        }
#endif
    }
    ImGui::End();
}

} // namespace aether::gameplay
