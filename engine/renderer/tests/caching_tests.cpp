// caching_tests.cpp — instanced secondary views and skipping unchanged work (shadow maps, GI probe
// and reflection captures) on the validating mock device.
#include "gpu_data.h"
#include "mock_device.h"

#include "aether/renderer/instance_flags.h"
#include "aether/renderer/renderer.h"

#include <doctest/doctest.h>

#include <cmath>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

using namespace aether;
using namespace aether::renderer;

namespace {
// One shadow-casting point light surrounded by a ring of cubes; GI and reflections off by default.
struct Fixture {
    test::MockDevice          device;
    std::unique_ptr<Renderer> r;
    rhi::TextureHandle        target;
    MeshHandle                cube, pyramid, skinned;
    MaterialHandle            red, blue, masked;
    RenderScene               s;

    Fixture() {
        auto created = Renderer::create(RendererDesc{ &device, UVec2(160, 90) });
        REQUIRE(created);
        r = std::move(created.value());
        target = device.make_target(160, 90);

        std::vector<Vertex>     verts(4);
        std::vector<SkinVertex> skin(4);
        for (u32 i = 0; i < 4; ++i) {
            verts[i].position = Vec3(f32(i & 1) - 0.5f, f32(i >> 1) - 0.5f, 0.0f);
            verts[i].normal = Vec3(0.0f, 0.0f, 1.0f);
            skin[i].weights = Vec4(1.0f, 0.0f, 0.0f, 0.0f);
        }
        const std::vector<u32> indices{ 0, 1, 3, 0, 3, 2 };
        MeshUpload             mu;
        mu.vertices = verts;
        mu.indices = indices;
        cube = r->register_mesh(mu);
        pyramid = r->register_mesh(mu); // a second mesh: its own arena range
        mu.skin = skin;
        skinned = r->register_mesh(mu);

        MaterialDesc md;
        red = r->register_material(md);
        md.base_color = Vec4(0.0f, 0.0f, 1.0f, 1.0f);
        blue = r->register_material(md);
        md.blend = BlendMode::Masked;
        masked = r->register_material(md);

        s.view.view = look_at(Vec3(0, 5, 20), Vec3(0, 0, 0), Vec3(0, 1, 0));
        s.view.proj = perspective(60.0f * kDeg2Rad, 16.0f / 9.0f, 0.1f, 500.0f);
        s.view.view_proj = s.view.proj * s.view.view;
        s.view.camera_position = Vec3(0, 5, 20);
        RenderLight l;
        l.type = LightType::Point;
        l.range = 15.0f;
        l.cast_shadows = true;
        s.lights.push_back(l);
        for (u32 i = 0; i < 64; ++i) {
            add(cube, i % 2 ? red : blue, ring(i, 64, 5.0f));
        }
        add(cube, red, Vec3(0.0f, 5.0f, 0.0f)); // one above and one below: all six faces see something
        add(cube, red, Vec3(0.0f, -5.0f, 0.0f));
    }

    static Vec3 ring(u32 i, u32 n, f32 radius) {
        const f32 a = 6.2831853f * static_cast<f32>(i) / static_cast<f32>(n);
        return Vec3(std::cos(a) * radius, static_cast<f32>(i % 5) - 2.0f, std::sin(a) * radius);
    }
    RenderMeshInstance& add(MeshHandle mesh, MaterialHandle material, Vec3 pos) {
        RenderMeshInstance inst;
        inst.mesh = mesh;
        inst.material = material;
        inst.transform = glm::translate(Mat4(1.0f), pos);
        inst.flags = instance_flags::kCastShadow;
        s.instances.push_back(inst);
        return s.instances.back();
    }
    void frame() {
        device.state.log.clear();
        device.state.indexed_draws.clear();
        r->render(s, device.cmd_, RenderTarget{ target, rhi::Format::BGRA8Unorm, UVec2(160, 90) });
        CHECK(device.cmd_.balanced());
        for (const std::string& e : device.state.errors) {
            MESSAGE(e);
        }
        CHECK(device.state.errors.empty());
    }
    [[nodiscard]] const RendererStats& stats() const { return r->stats(); }
    [[nodiscard]] bool logged(const std::string& group) const {
        for (const std::string& line : device.state.log) {
            if (line == "group " + group) {
                return true;
            }
        }
        return false;
    }
    // Draws / instances recorded inside debug groups of this name.
    [[nodiscard]] std::pair<u32, u32> draws(const std::string& group) const {
        std::pair<u32, u32> out{ 0, 0 };
        for (const test::MockDraw& d : device.state.indexed_draws) {
            if (d.group == group) {
                ++out.first;
                out.second += d.instance_count;
            }
        }
        return out;
    }
    void enable_gi() {
        s.gi.enabled = true;
        s.gi.min = Vec3(-6.0f);
        s.gi.max = Vec3(6.0f);
        s.gi.probe_counts = UVec3(2u);
        r->settings().gi_probes_per_frame = 4;
    }
};
constexpr u32 kFaces = kPointShadowFaces;
} // namespace

TEST_CASE("secondary views draw each mesh once per view, whatever the materials") {
    Fixture f;
    f.frame();
    const auto [cube_draws, cube_instances] = f.draws("PointShadowFace");
    CHECK(cube_draws == kFaces);      // one instanced draw per face, red and blue together
    CHECK(cube_instances >= 64);      // every cube is in at least one face

    // Another mesh, an alpha-masked material (other pipeline) and a skinned instance split batches.
    for (u32 i = 0; i < 32; ++i) {
        f.add(f.pyramid, i % 2 ? f.red : f.blue, Fixture::ring(i, 32, 4.0f));
        f.add(f.cube, f.masked, Fixture::ring(i, 32, 6.0f));
    }
    for (u32 i = 0; i < 8; ++i) {
        RenderMeshInstance& sk = f.add(f.skinned, f.red, Fixture::ring(i, 8, 3.0f));
        sk.flags |= instance_flags::kSkinned;
        sk.first_joint = 0;
        sk.joint_count = 1;
    }
    f.s.joint_matrices = { Mat4(1.0f) };
    f.enable_gi();
    f.frame();
    CHECK(f.draws("PointShadowFace").first <= 4 * kFaces);
    CHECK(f.draws("PointShadowFace").second >= 136);
    const u32 gi_faces = f.stats().gi_probes_updated * kFaces;
    CHECK(f.draws("GI.CaptureFace").first <= 3 * gi_faces); // masked cubes share the capture pipeline
    CHECK(f.draws("GI.CaptureFace").second > f.draws("GI.CaptureFace").first * 4);
}

TEST_CASE("instance lists that cannot be allocated fall back to one draw per instance") {
    Fixture f;
    for (u32 i = 0; i < 20000; ++i) {
        f.add(f.cube, f.red, Fixture::ring(i, 20000, 7.0f));
    }
    f.r->settings().shadow_caching = false;
    f.device.state.fail_buffers_named = "InstanceList"; // it has to grow past its start size
    for (int i = 0; i < 3; ++i) {
        f.frame();
    }
    const auto [draws, instances] = f.draws("PointShadowFace");
    CHECK(draws == instances);
    CHECK(draws >= 20064);
    f.device.state.fail_buffers_named.clear();
    f.frame();
    CHECK(f.draws("PointShadowFace").first == kFaces);
}

TEST_CASE("shadow cache: maps are re-rendered only when the light or a caster in range changes") {
    Fixture f;
    f.add(f.cube, f.masked, Vec3(3, 0, 0));
    f.add(f.cube, f.red, Vec3(100, 0, 0)); // far outside the light's range
    const usize far_cube = f.s.instances.size() - 1;
    auto rendered = [&] {
        f.frame();
        const u32 n = f.stats().shadow_maps_rendered;
        CHECK(n + f.stats().shadow_maps_cached == kFaces);
        CHECK(f.logged("PointShadowFace") == (n > 0));
        return n;
    };
    auto move = [&](usize i, Vec3 d) { f.s.instances[i].transform = glm::translate(f.s.instances[i].transform, d); };
    CHECK(rendered() == kFaces);
    CHECK(rendered() == 0);
    CHECK(f.stats().point_shadow_maps == 1); // still in use
    // ... and its contents are never discarded: no barrier from Undefined on a kept map.
    u32 map = 0;
    for (const auto& [id, desc] : f.device.state.textures) {
        if (std::string_view(desc.debug_name) == "PointShadowMaps") {
            map = id;
        }
    }
    REQUIRE(map != 0);
    for (const std::string& line : f.device.state.log) {
        CHECK_FALSE(line.starts_with("barrier " + std::to_string(map) + " 0->"));
    }

    move(far_cube, Vec3(1, 0, 0));
    CHECK(rendered() == 0);
    move(0, Vec3(0, 0.1f, 0));
    CHECK(rendered() == kFaces);
    CHECK(rendered() == 0);
    move(0, Vec3(200, 0, 0)); // leaves the range
    CHECK(rendered() == kFaces);
    f.s.instances[far_cube].transform = Mat4(1.0f); // enters it
    CHECK(rendered() == kFaces);
    f.s.instances[far_cube].flags = 0; // stops casting
    CHECK(rendered() == kFaces);
    f.s.instances[1].mesh = f.pyramid;
    CHECK(rendered() == kFaces);

    MaterialDesc md;
    md.base_color = Vec4(0.0f, 1.0f, 0.0f, 1.0f);
    f.r->update_material(f.red, md); // opaque colour: invisible to a depth map
    CHECK(rendered() == 0);
    md.blend = BlendMode::Masked;
    md.alpha_cutoff = 0.9f;
    f.r->update_material(f.masked, md);
    CHECK(rendered() == kFaces);

    f.s.lights[0].position = Vec3(0.5f, 0, 0);
    CHECK(rendered() == kFaces);
    f.s.lights[0].intensity = 7.0f; // shading only
    CHECK(rendered() == 0);
    f.r->settings().point_shadow_map_size = 256;
    CHECK(rendered() == kFaces);
    CHECK(f.r->reload_shaders());
    CHECK(rendered() == kFaces);
    CHECK(rendered() == 0);
    f.r->settings().shadow_caching = false;
    CHECK(rendered() == kFaces);
    f.r->settings().shadow_caching = true;

    // A skinned caster (its palette may change any time) keeps the light dynamic.
    RenderMeshInstance& sk = f.add(f.skinned, f.red, Vec3(2, 0, 0));
    sk.flags |= instance_flags::kSkinned;
    sk.first_joint = 0;
    sk.joint_count = 1;
    f.s.joint_matrices = { Mat4(1.0f) };
    CHECK(rendered() == kFaces);
    CHECK(rendered() == kFaces);
    f.s.instances.pop_back();
    CHECK(rendered() == kFaces);
    CHECK(rendered() == 0);
}

TEST_CASE("GI captures slow to a trickle once converged and resume on any change") {
    Fixture f;
    f.enable_gi(); // 8 probes, 4 per frame
    f.r->settings().gi_converge_refreshes = 2;
    auto updated = [&] {
        f.frame();
        return f.stats().gi_probes_updated;
    };
    auto converge = [&] {
        for (int i = 0; i < 4; ++i) {
            CHECK(updated() == 4);
        }
        CHECK(updated() == 1);
        CHECK(updated() == 1);
    };
    converge();
    f.s.view.view = look_at(Vec3(1, 5, 20), Vec3(0, 0, 0), Vec3(0, 1, 0)); // the camera is not a change
    CHECK(updated() == 1);
    f.s.lights[0].intensity = 2.0f;
    converge();
    f.s.instances[3].transform = Mat4(1.0f);
    converge();
    MaterialDesc md;
    md.emissive = Vec3(1.0f);
    f.r->update_material(f.red, md);
    converge();
    f.s.environment.ambient_intensity = 0.5f;
    converge();
    f.r->settings().gi_capture_size = 8;
    converge();

    f.r->settings().gi_idle_probes_per_frame = 0; // stop entirely; the volume keeps shading
    CHECK(updated() == 0);
    CHECK_FALSE(f.logged("GI.CaptureFace"));
    CHECK(f.stats().gi_probes == 8);
    f.r->settings().gi_converge_refreshes = 0; // never slow down
    CHECK(updated() == 4);
}

TEST_CASE("realtime reflection captures slow down when nothing changes") {
    Fixture         f;
    ReflectionProbe p;
    p.id = 1;
    p.box_min = Vec3(-6.0f);
    p.box_max = Vec3(6.0f);
    f.s.reflection_probes = { p };
    f.r->settings().reflection_converge_captures = 2;
    f.r->settings().reflection_idle_interval = 3;
    auto captures = [&](int frames) {
        u32 n = 0;
        for (int i = 0; i < frames; ++i) {
            f.frame();
            n += f.stats().reflection_captures;
        }
        return n;
    };
    CHECK(captures(2) == 2); // the new probe, then once more with nothing changed
    CHECK(captures(9) == 3); // every third frame
    f.s.lights[0].intensity = 2.0f;
    CHECK(captures(2) == 2);
    f.r->settings().reflection_idle_interval = 0;
    CHECK(captures(4) == 0);

    // While GI is still converging the captures (which see it) keep the full rate.
    f.enable_gi();
    f.r->settings().gi_converge_refreshes = 2;
    CHECK(captures(4) == 4);
    CHECK(captures(8) == 0); // then they have settled too
}
