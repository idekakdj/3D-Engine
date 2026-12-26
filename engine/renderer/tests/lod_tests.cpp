// lod_tests.cpp — level-of-detail selection math, per-view batching by level, and shadow caching.
#include "lod.h"
#include "meshlets.h"
#include "mock_device.h"

#include "aether/renderer/instance_flags.h"
#include "aether/renderer/renderer.h"

#include <doctest/doctest.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace aether;
using namespace aether::renderer;

namespace {
LodTable chain() {
    LodTable t;
    t.count = 3;
    t.error[1] = 0.01f;
    t.error[2] = 0.04f;
    return t;
}
} // namespace

TEST_CASE("lod: the coarsest level within the pixel threshold is chosen") {
    const LodTable t = chain();
    // 1000 px per unit at distance 1, threshold 1 px: level i needs distance >= 1000 * error.
    const LodView v = make_lod_view(Vec3(0.0f), 1000.0f, 1.0f, 0.1f, false);
    CHECK(select_lod(t, 1.0f, 5.0f, v.k) == 0);
    CHECK(select_lod(t, 1.0f, 10.5f, v.k) == 1);
    CHECK(select_lod(t, 1.0f, 39.0f, v.k) == 1);
    CHECK(select_lod(t, 1.0f, 41.0f, v.k) == 2);
    CHECK(select_lod(t, 2.0f, 41.0f, v.k) == 1); // twice as large on screen
    CHECK(select_lod(t, 1.0f, 41.0f, make_lod_view(Vec3(0.0f), 1000.0f, 0.5f, 0.1f, false).k) == 1);
    CHECK(select_lod(t, 1.0f, 1.0e9f, make_lod_view(Vec3(0.0f), 1000.0f, 0.0f, 0.1f, false).k) == 0);
    CHECK(select_lod(LodTable{}, 1.0f, 1.0e9f, v.k) == 0);
}

TEST_CASE("lod: hysteresis delays coarsening only") {
    const LodTable t = chain();
    const f32      k = 1000.0f;
    CHECK(select_lod(t, 1.0f, 11.0f, k, 0) == 0);  // over the threshold distance, within the margin
    CHECK(select_lod(t, 1.0f, 13.0f, k, 0) == 1);  // 10 / 0.8 = 12.5
    CHECK(select_lod(t, 1.0f, 11.0f, k, 1) == 1);  // already there: stays
    CHECK(select_lod(t, 1.0f, 9.0f, k, 1) == 0);   // refines at once
    CHECK(select_lod(t, 1.0f, 41.0f, k, 0) == 1);  // two levels away: only as far as the margin allows
    CHECK(select_lod(t, 1.0f, 41.0f, k, -1) == 2); // no history
}

TEST_CASE("lod: distance and scale") {
    const AABB    box{ Vec3(-1.0f), Vec3(1.0f) };
    const LodView v = make_lod_view(Vec3(0.0f, 0.0f, 5.0f), 1.0f, 1.0f, 0.1f, false);
    CHECK(lod_distance(v, box) == doctest::Approx(4.0f));
    CHECK(lod_distance(make_lod_view(Vec3(0.0f), 1.0f, 1.0f, 0.1f, false), box) == doctest::Approx(0.1f));
    CHECK(lod_distance(make_lod_view(Vec3(50.0f), 1.0f, 1.0f, 0.1f, true), box) == 1.0f);
    CHECK(lod_scale(glm::scale(Mat4(1.0f), Vec3(1.0f, 3.0f, 2.0f))) == doctest::Approx(3.0f));
}

TEST_CASE("lod: meshlets of a coarser range cover exactly its triangles") {
    std::vector<Vertex> verts(4);
    for (u32 i = 0; i < 4; ++i) {
        verts[i].position = Vec3(f32(i & 1), f32(i >> 1), 0.0f);
    }
    const std::vector<u32>     indices{ 0, 1, 3, 0, 3, 2, 0, 1, 3 };
    const std::vector<Submesh> ranges{ Submesh{ 0, 6, 0, {} }, Submesh{ 6, 3, 0, {} } };
    const MeshletBuild         b = build_meshlets(verts, indices, ranges);
    REQUIRE(b.submeshes.size() == 2);
    CHECK(b.submeshes[1].first == b.submeshes[0].first + b.submeshes[0].count);
    u32 triangles = 0;
    for (u32 m = b.submeshes[1].first; m < b.submeshes[1].first + b.submeshes[1].count; ++m) {
        triangles += b.meshlets[m].triangle_count;
    }
    CHECK(triangles == 1);
}

namespace {
// A grid of 8 x 8 quads (384 indices) with a two-level chain that reuses its first triangles.
struct LodFixture {
    test::MockDevice          device;
    std::unique_ptr<Renderer> r;
    rhi::TextureHandle        target;
    MeshHandle                mesh;
    MaterialHandle            material;
    RenderScene               s;

    LodFixture() {
        auto created = Renderer::create(RendererDesc{ &device, UVec2(160, 90) });
        REQUIRE(created);
        r = std::move(created.value());
        target = device.make_target(160, 90);

        std::vector<Vertex> verts(81);
        std::vector<u32>    indices;
        for (u32 y = 0; y < 9; ++y) {
            for (u32 x = 0; x < 9; ++x) {
                verts[y * 9 + x].position = Vec3(f32(x) / 8.0f - 0.5f, f32(y) / 8.0f - 0.5f, 0.0f);
                verts[y * 9 + x].normal = Vec3(0.0f, 0.0f, 1.0f);
                if (x < 8 && y < 8) {
                    const u32 a = y * 9 + x;
                    indices.insert(indices.end(), { a, a + 1, a + 10, a, a + 10, a + 9 });
                }
            }
        }
        const std::vector<u32>        lod_indices(indices.begin(), indices.begin() + 12);
        const std::vector<SubmeshLod> lods{ SubmeshLod{ 0, 0, 12, 0.1f } };
        MeshUpload                    up;
        up.vertices = verts;
        up.indices = indices;
        up.lod_indices = lod_indices;
        up.lods = lods;
        mesh = r->register_mesh(up);
        material = r->register_material(MaterialDesc{});

        camera(Vec3(0.0f, 0.0f, 3.0f));
        RenderLight l;
        l.type = LightType::Point;
        l.range = 40.0f;
        l.cast_shadows = true;
        s.lights.push_back(l);
        r->settings().point_shadow_map_size = 512;
        add(Vec3(0.0f, 0.0f, -2.0f));  // near the light and the camera
        add(Vec3(0.0f, 0.0f, -30.0f)); // far from both
    }
    void camera(Vec3 eye) {
        s.view.view = look_at(eye, eye + Vec3(0.0f, 0.0f, -1.0f), Vec3(0.0f, 1.0f, 0.0f));
        s.view.proj = perspective(60.0f * kDeg2Rad, 16.0f / 9.0f, 0.1f, 500.0f);
        s.view.view_proj = s.view.proj * s.view.view;
        s.view.camera_position = eye;
    }
    void add(Vec3 pos) {
        RenderMeshInstance inst;
        inst.mesh = mesh;
        inst.material = material;
        inst.transform = glm::translate(Mat4(1.0f), pos);
        inst.flags = instance_flags::kCastShadow;
        s.instances.push_back(inst);
    }
    void frame() {
        device.state.indexed_draws.clear();
        r->render(s, device.cmd_, RenderTarget{ target, rhi::Format::BGRA8Unorm, UVec2(160, 90) });
        CHECK(device.state.errors.empty());
    }
    // index count -> instances drawn with it, inside debug groups of this name.
    [[nodiscard]] std::map<u32, u32> levels(const std::string& group) const {
        std::map<u32, u32> out;
        for (const test::MockDraw& d : device.state.indexed_draws) {
            if (d.group == group) {
                out[d.index_count] += d.instance_count;
            }
        }
        return out;
    }
};
} // namespace

TEST_CASE("lod: views batch by level; shadow levels come from the light and keep the cache") {
    LodFixture f;
    f.r->settings().gpu_culling = false; // the CPU path records every level as a draw
    f.frame();
    // The far grid casts into the -Z face at its coarse level, the near one at full detail.
    std::map<u32, u32> shadow = f.levels("PointShadowFace");
    CHECK(shadow[384] >= 1);
    CHECK(shadow[12] >= 1);
    CHECK(f.levels("DepthPrepass") == std::map<u32, u32>{ { 384, 1 }, { 12, 1 } });
    CHECK(f.levels("Opaque+Masked") == f.levels("DepthPrepass"));
    CHECK(f.r->stats().triangles_full % 128 == 0); // whole LOD 0 grids
    CHECK(f.r->stats().triangles < f.r->stats().triangles_full);

    f.camera(Vec3(0.0f, 0.0f, -28.0f)); // now right in front of the far grid
    f.frame();
    CHECK(f.levels("DepthPrepass") == std::map<u32, u32>{ { 384, 1 } }); // the near one is behind
    CHECK(f.r->stats().shadow_maps_rendered == 0);                       // the camera changes no map
    CHECK(f.r->stats().shadow_maps_cached == 6);

    f.r->settings().lod_pixel_error = 0.001f; // everything full detail: cached maps are stale
    f.frame();
    CHECK(f.r->stats().shadow_maps_rendered == 6);
    CHECK(f.levels("PointShadowFace").count(12) == 0);

    f.r->settings().lod_pixel_error = 1.0f;
    f.r->settings().lod = false;
    f.camera(Vec3(0.0f, 0.0f, 3.0f));
    f.frame();
    CHECK(f.levels("DepthPrepass").count(12) == 0);
    CHECK(f.levels("PointShadowFace").count(12) == 0);
    CHECK(f.r->stats().triangles == f.r->stats().triangles_full);
}
