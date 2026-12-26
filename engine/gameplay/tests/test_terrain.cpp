// Terrain: file format (round trip, damage), height queries, brushes and undo records, chunk
// meshes / LOD (no cracks), texture bake, and agreement with physics, scripts' queries and codecs.
#include "aether/gameplay/component_codecs.h"
#include "aether/gameplay/components.h"
#include "aether/gameplay/terrain.h"
#include "aether/gameplay/terrain_edit.h"
#include "aether/gameplay/terrain_mesh.h"
#include "aether/gameplay/terrain_scene.h"
#include "aether/physics/components.h"
#include "aether/physics/physics_world.h"
#include "aether/scene/components.h"
#include "aether/scene/scene_serializer.h"
#include "aether/scene/transform_utils.h"
#include "aether/scene/world.h"
#if AE_WITH_SCRIPTING
#include "aether/scripting/script_vm.h"
#include "post_lua_bindings.h"
#include "terrain_lua_bindings.h"
#endif

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>

using namespace aether;
using namespace aether::gameplay;

namespace {

// A bumpy test terrain: rolling hills plus a sharp ridge.
std::shared_ptr<TerrainData> bumpy(u32 samples, const TerrainShapeParams& p) {
    auto d = std::make_shared<TerrainData>(samples);
    generate_terrain_hills(*d, p, 3u, 14.0f, 40.0f);
    for (u32 z = 0; z < d->samples(); ++z) {
        d->set_height(d->samples() / 2, z, static_cast<u16>(d->height(d->samples() / 2, z) + 4000));
    }
    d->mark_all_dirty();
    d->commit();
    return d;
}

// Height of the triangle mesh of `level` at grid position (gx, gz) in chunk quads.
f32 lod_height(const TerrainChunkMesh& m, u32 quads, u32 level, u32 gx, u32 gz) {
    const u32 s = 1u << level, row = quads + 1;
    const u32 x0 = std::min(gx / s * s, quads - s), z0 = std::min(gz / s * s, quads - s);
    const f32 fx = static_cast<f32>(gx - x0) / static_cast<f32>(s), fz = static_cast<f32>(gz - z0) / static_cast<f32>(s);
    auto      h  = [&](u32 x, u32 z) { return m.vertices[z * row + x].position.y; };
    if (fz >= fx) {
        return h(x0, z0) + (h(x0 + s, z0 + s) - h(x0, z0 + s)) * fx + (h(x0, z0 + s) - h(x0, z0)) * fz;
    }
    return h(x0, z0) + (h(x0 + s, z0) - h(x0, z0)) * fx + (h(x0 + s, z0 + s) - h(x0 + s, z0)) * fz;
}

} // namespace

TEST_CASE("terrain: resolution is clamped to 2^k + 1") {
    CHECK(TerrainData::clamp_resolution(0) == 33);
    CHECK(TerrainData::clamp_resolution(129) == 129);
    CHECK(TerrainData::clamp_resolution(200) == 257);
    CHECK(TerrainData::clamp_resolution(100000) == 1025);

    // Change tracking is local: an edit dirties its chunk, not the ones a tile or more away.
    TerrainData d(257);
    const u64   before = d.revision();
    d.mark_dirty(TerrainRect{ 40, 40, 44, 44 }, false);
    CHECK(d.paint_revision(TerrainRect{ 32, 32, 64, 64 }) > before);
    CHECK(d.height_revision(TerrainRect{ 32, 32, 64, 64 }) <= before);
    CHECK(d.paint_revision(TerrainRect{ 64, 32, 96, 64 }) <= before);
}

TEST_CASE("terrain: file round trip, damaged files are rejected") {
    TerrainData d(65);
    d.set_height(3, 5, 40000);
    d.set_weights(3, 5, { 10, 20, 30, 195 });
    d.images()[2].assign(static_cast<usize>(kTerrainImageSize) * kTerrainImageSize * 3, 77);
    const std::vector<u8> bytes = d.serialize();

    auto r = TerrainData::deserialize(bytes);
    REQUIRE(r.has_value());
    CHECK((*r)->samples() == 65);
    CHECK((*r)->height(3, 5) == 40000);
    CHECK((*r)->weights(3, 5)[3] == 195);
    CHECK((*r)->images()[2] == d.images()[2]);
    CHECK((*r)->images()[0].empty());
    CHECK_FALSE((*r)->unsaved());

    for (const usize cut : { usize{ 0 }, usize{ 3 }, usize{ 23 }, usize{ 24 }, bytes.size() / 2, bytes.size() - 1 }) {
        CHECK_FALSE(TerrainData::deserialize(std::span(bytes).first(cut)).has_value());
    }
    // Every header field and a payload byte.
    for (const usize at : { usize{ 0 }, usize{ 4 }, usize{ 8 }, usize{ 9 }, usize{ 11 }, usize{ 12 }, usize{ 16 }, usize{ 30 },
                            bytes.size() - 1 }) {
        std::vector<u8> broken = bytes;
        broken[at] ^= 0x41;
        CHECK_FALSE(TerrainData::deserialize(broken).has_value());
    }
    std::vector<u8> longer = bytes;
    longer.push_back(0);
    CHECK_FALSE(TerrainData::deserialize(longer).has_value());

    const auto dir = std::filesystem::temp_directory_path() / "aether_terrain_test";
    std::filesystem::remove_all(dir);
    TerrainLibrary lib;
    lib.set_content_root(dir);
    CHECK(lib.file_of("../outside.aeterrain").empty());
    CHECK(lib.file_of("/etc/passwd").empty());
    CHECK(lib.get("terrain/missing.aeterrain") == nullptr);
    auto data = std::make_shared<TerrainData>(33);
    data->set_unsaved(true);
    lib.put("terrain/a.aeterrain", data);
    CHECK(lib.has_unsaved());
    REQUIRE(lib.save_unsaved().has_value());
    CHECK_FALSE(lib.has_unsaved());
    lib.clear();
    REQUIRE(lib.get("terrain/a.aeterrain") != nullptr);
    std::ofstream(dir / "terrain" / "bad.aeterrain") << "garbage";
    CHECK(lib.get("terrain/bad.aeterrain") == nullptr);
    std::filesystem::remove_all(dir);
}

TEST_CASE("terrain: brushes") {
    const TerrainShapeParams p{ 64.0f, 32.0f };
    TerrainData              d(65); // 1 m cells
    TerrainBrush             b;
    b.radius = 8.0f;

    CHECK(terrain_brush_weight(0.0f, 8.0f, 0.5f) == 1.0f);
    CHECK(terrain_brush_weight(4.0f, 8.0f, 0.5f) == 1.0f);
    CHECK(terrain_brush_weight(6.0f, 8.0f, 0.5f) == doctest::Approx(0.5f));
    CHECK(terrain_brush_weight(8.0f, 8.0f, 0.5f) == 0.0f);

    const TerrainRect r = apply_terrain_brush(d, p, b, 0.0f, 0.0f, 0.5f);
    CHECK(r.x0 == 24);
    CHECK(r.x1 == 40);
    CHECK(terrain_height_at(d, p, 0.0f, 0.0f) == doctest::Approx(3.0f).epsilon(0.01)); // 6 m/s for 0.5 s
    CHECK(terrain_height_at(d, p, 12.0f, 0.0f) == 0.0f);

    b.invert = true; // Shift lowers
    apply_terrain_brush(d, p, b, 0.0f, 0.0f, 0.5f);
    CHECK(terrain_height_at(d, p, 0.0f, 0.0f) == doctest::Approx(0.0f).epsilon(0.01));
    b.invert = false;

    apply_terrain_brush(d, p, b, 0.0f, 0.0f, 1.0f);
    d.set_height(32, 32, 60000); // a spike
    const f32 peak = terrain_height_at(d, p, 0.0f, 0.0f);
    b.mode = TerrainBrushMode::Smooth;
    b.strength = 1.0f;
    apply_terrain_brush(d, p, b, 0.0f, 0.0f, 1.0f);
    CHECK(terrain_height_at(d, p, 0.0f, 0.0f) < peak);

    b.mode = TerrainBrushMode::Flatten;
    b.falloff = 0.0f;
    b.flatten_height = 2.0f;
    apply_terrain_brush(d, p, b, 0.0f, 0.0f, 3.0f);
    CHECK(terrain_height_at(d, p, 3.0f, 2.0f) == doctest::Approx(2.0f).epsilon(0.01));

    b.mode = TerrainBrushMode::Paint;
    b.layer = 3;
    apply_terrain_brush(d, p, b, 0.0f, 0.0f, 1.0f);
    CHECK(d.weights(32, 32) == std::array<u8, 4>{ 0, 0, 0, 255 });
    b.strength = 0.1f;
    b.layer = 2;
    apply_terrain_brush(d, p, b, 0.0f, 0.0f, 0.1f);
    const auto w = d.weights(32, 32);
    CHECK(w[0] + w[1] + w[2] + w[3] == 255);
    CHECK(w[2] > 0);
    CHECK(w[3] > 0);
    b.invert = true;
    b.strength = 1.0f;
    b.layer = 3;
    apply_terrain_brush(d, p, b, 0.0f, 0.0f, 2.0f);
    CHECK(d.weights(32, 32)[3] == 0);

    b.mode = TerrainBrushMode::Hills;
    b.invert = false;
    const u64 before = d.revision();
    apply_terrain_brush(d, p, b, 20.0f, 20.0f, 1.0f);
    CHECK(d.revision() > before);
    CHECK(apply_terrain_brush(d, p, b, 500.0f, 500.0f, 1.0f).empty());
    CHECK(apply_terrain_brush(d, p, b, std::nanf(""), 0.0f, 1.0f).empty());
}

TEST_CASE("terrain: a stroke records only the changed tiles; undo and redo restore them") {
    const TerrainShapeParams p{ 256.0f, 64.0f };
    auto                     d = bumpy(257, p);
    const std::vector<u16>   before(d->heights().begin(), d->heights().end());

    TerrainBrush b;
    b.radius = 10.0f;
    TerrainStroke stroke(d);
    CHECK(d->stroke_active);
    const u64 committed = d->committed_revision();
    for (int i = 0; i < 10; ++i) {
        stroke.apply(p, b, -60.0f + static_cast<f32>(i), -60.0f, 1.0f / 60.0f);
    }
    CHECK(d->committed_revision() == committed); // physics waits for the end of the stroke
    const TerrainEdit edit = stroke.finish();
    CHECK_FALSE(d->stroke_active);
    CHECK(d->committed_revision() > committed);
    REQUIRE_FALSE(edit.empty());
    CHECK(edit.tiles.size() <= 4);
    CHECK(edit.bytes() < 64u * 1024u);
    const std::vector<u16> after(d->heights().begin(), d->heights().end());
    CHECK(after != before);
    apply_terrain_edit(*d, edit, false);
    CHECK(std::equal(before.begin(), before.end(), d->heights().begin()));
    apply_terrain_edit(*d, edit, true);
    CHECK(std::equal(after.begin(), after.end(), d->heights().begin()));

    TerrainStroke nothing(d);
    CHECK(nothing.finish().empty());
}

TEST_CASE("terrain: LOD selection has hysteresis") {
    CHECK(select_terrain_lod(0.0f, 50.0f, 4, 0xFF) == 0);
    CHECK(select_terrain_lod(60.0f, 50.0f, 4, 0xFF) == 1);
    CHECK(select_terrain_lod(1000.0f, 50.0f, 4, 0xFF) == 3);
    CHECK(select_terrain_lod(52.0f, 50.0f, 4, 0) == 0); // just past the limit: stays
    CHECK(select_terrain_lod(60.0f, 50.0f, 4, 0) == 1);
    CHECK(select_terrain_lod(48.0f, 50.0f, 4, 1) == 1); // just inside: stays coarse
    CHECK(select_terrain_lod(40.0f, 50.0f, 4, 1) == 0);
    CHECK(distance_to_aabb(AABB{ Vec3(0), Vec3(1) }, Vec3(0.5f)) == 0.0f);
    CHECK(distance_to_aabb(AABB{ Vec3(0), Vec3(1) }, Vec3(4.0f, 0.5f, 0.5f)) == doctest::Approx(3.0f));

    const TerrainLayout km = terrain_layout(1025, 1024.0f);
    CHECK(km.quads == 64);
    CHECK(km.chunks == 16);
    CHECK(km.lods == 5);
    const TerrainLayout small = terrain_layout(257, 256.0f);
    CHECK(small.chunks * small.quads == 256);
}

TEST_CASE("terrain: chunk edges match at equal LOD and skirts cover every LOD mismatch") {
    const TerrainShapeParams p{ 256.0f, 64.0f };
    auto                     d = bumpy(257, p);
    const TerrainLayout      l = terrain_layout(d->samples(), p.size);
    const u32                q = l.quads, row = q + 1;
    f32                      worst_gap = 0.0f;
    for (u32 cx = 0; cx + 1 < l.chunks; ++cx) {
        const TerrainChunkMesh a = build_terrain_chunk(*d, p, l, cx, 3);
        const TerrainChunkMesh b = build_terrain_chunk(*d, p, l, cx + 1, 3);
        for (u32 k = 0; k <= q; ++k) { // the shared samples are identical (position and normal)
            const Vertex& va = a.vertices[k * row + q];
            const Vertex& vb = b.vertices[k * row];
            CHECK(va.position == vb.position);
            CHECK(va.normal == vb.normal);
        }
        for (u32 la = 0; la < l.lods; ++la) {
            for (u32 lb = 0; lb < l.lods; ++lb) {
                for (u32 k = 0; k <= q; ++k) {
                    const f32 ha = lod_height(a, q, la, q, k), hb = lod_height(b, q, lb, 0, k);
                    const f32 gap = std::abs(ha - hb);
                    worst_gap     = std::max(worst_gap, gap);
                    // The higher side's skirt reaches below the lower side.
                    CHECK(gap <= (ha > hb ? a.skirt_depth : b.skirt_depth) + 1e-4f);
                }
            }
        }
        // Triangles of every LOD are valid and face up (grid) and the index ranges are complete.
        for (const Submesh& sm : a.lods) {
            const u32 level = static_cast<u32>(&sm - a.lods.data());
            const u32 quads = q >> level;
            CHECK(sm.index_count == (quads * quads + 4 * quads) * 6);
            for (u32 i = 0; i < quads * quads * 6; i += 3) {
                const Vec3 v0 = a.vertices[a.indices[sm.first_index + i]].position;
                const Vec3 v1 = a.vertices[a.indices[sm.first_index + i + 1]].position;
                const Vec3 v2 = a.vertices[a.indices[sm.first_index + i + 2]].position;
                REQUIRE(glm::cross(v1 - v0, v2 - v0).y > 0.0f);
            }
        }
    }
    CHECK(worst_gap > 0.1f); // the test terrain really does produce mismatches
}

TEST_CASE("terrain: weight map follows the paint and puts rock on slopes") {
    TerrainComponent c;
    c.size       = 64.0f;
    c.max_height = 128.0f;
    TerrainData         d(65);
    const TerrainLayout l   = terrain_layout(65, 64.0f);
    const u32           row = l.quads + 1;
    d.set_weights(static_cast<u32>(terrain_chunk_rect(l, 1, 0).x0) + 2, 3, { 0, 0, 255, 0 });
    auto map = bake_terrain_weights(d, c, l, 1, 0);
    REQUIRE(map.size() == static_cast<usize>(row) * row * 4);
    CHECK(map[0] == 255); // flat ground: layer 0
    CHECK(map[1] == 0);
    CHECK(map[(3 * row + 2) * 4 + 2] == 255); // the painted sample
    for (u32 z = 0; z < 65; ++z) { // a 60 degree ramp
        for (u32 x = 0; x < 65; ++x) {
            d.set_height(x, z, static_cast<u16>(kTerrainZeroHeight + x * 700));
        }
    }
    map = bake_terrain_weights(d, c, l, 0, 0);
    CHECK(map[(row + 5) * 4 + 1] == 255);
    c.auto_rock = false;
    CHECK(bake_terrain_weights(d, c, l, 0, 0)[(row + 5) * 4 + 1] == 0);
}

TEST_CASE("terrain: layer textures hold the images or the tiling grain") {
    std::array<TerrainImage, kTerrainLayers> images;
    const TerrainLayerArray                  grain = build_terrain_layers(images);
    REQUIRE(grain.size == kTerrainGrainSize);
    REQUIRE(grain.pixels.size() == static_cast<usize>(grain.size) * grain.size * 4 * kTerrainLayers);
    for (u32 k = 0; k < kTerrainLayers; ++k) { // the average stays near a multiplier of 1
        CHECK(grain.mean[k].g > 0.7f);
        CHECK(grain.mean[k].g < 1.35f);
    }
    // It tiles: the first and last column differ no more than neighbouring columns do on average.
    auto column_step = [&](u32 a, u32 b) {
        f32 sum = 0.0f;
        for (u32 y = 0; y < grain.size; ++y) {
            sum += std::abs(static_cast<f32>(grain.pixels[(static_cast<usize>(y) * grain.size + a) * 4]) -
                            static_cast<f32>(grain.pixels[(static_cast<usize>(y) * grain.size + b) * 4]));
        }
        return sum / static_cast<f32>(grain.size);
    };
    CHECK(column_step(grain.size - 1, 0) < 1.5f * column_step(100, 101) + 1.0f);

    for (TerrainImage& i : images) {
        i.assign(static_cast<usize>(kTerrainImageSize) * kTerrainImageSize * 3, 255);
    }
    const TerrainLayerArray white = build_terrain_layers(images);
    CHECK(white.size == kTerrainImageSize);
    CHECK(white.scale[0] == 1.0f);
    CHECK(white.mean[3].r == doctest::Approx(1.0f));
    CHECK(build_terrain_noise().size() == static_cast<usize>(kTerrainNoiseSize) * kTerrainNoiseSize * 4);
}

TEST_CASE("terrain: heights agree between the mesh, physics and the height query; rays hit") {
    const auto root = std::filesystem::temp_directory_path() / "aether_terrain_physics";
    terrain_library().set_content_root(root);
    const TerrainShapeParams p{ 128.0f, 48.0f };
    auto                     d = bumpy(129, p);
    terrain_library().put("t.aeterrain", d);

    World w;
    register_gameplay_codecs(w);
    const Entity     e = w.create("Terrain");
    TerrainComponent c;
    c.data       = "t.aeterrain";
    c.size       = p.size;
    c.resolution = 129;
    c.max_height = p.max_height;
    w.add<TerrainComponent>(e, c);
    scene::set_local_position(w, e, Vec3(10.0f, 2.0f, -5.0f));
    w.update_transforms();

    physics::PhysicsWorld pw(w);
    sync_terrain_physics(w);
    pw.sync();
    CHECK(pw.has_body(e));

    const TerrainLayout l    = terrain_layout(129, p.size);
    const auto          mesh = build_terrain_chunk(*d, p, l, 1, 2);
    const auto          t    = terrain_of(w, e);
    REQUIRE(t.has_value());
    f32 worst = 0.0f;
    // Mesh vertices and points inside triangles.
    for (u32 i = 0; i < 400; ++i) {
        const f32 x = -53.0f + static_cast<f32>(i % 20) * 5.37f, z = -55.0f + static_cast<f32>(i / 20) * 5.61f;
        const f32  query = t->height_at(x + 10.0f, z - 5.0f);
        const auto hit   = pw.raycast(Vec3(x + 10.0f, 100.0f, z - 5.0f), Vec3(0, -1, 0), 200.0f);
        REQUIRE(hit.has_value());
        CHECK(hit->entity == e);
        worst = std::max(worst, std::abs(hit->point.y - query));
        const auto ray = raycast_terrains(w, Vec3(x + 10.0f, 100.0f, z - 5.0f), Vec3(0, -1, 0));
        REQUIRE(ray.has_value());
        CHECK(std::abs(ray->point.y - query) < 0.01f);
    }
    CHECK(worst < 0.06f); // Jolt quantises heights per block
    const u32 row = l.quads + 1;
    for (u32 j = 0; j <= l.quads; j += 5) {
        for (u32 i = 0; i <= l.quads; i += 5) {
            const Vec3 v = mesh.vertices[j * row + i].position;
            CHECK(v.y == doctest::Approx(terrain_height_at(*d, p, v.x, v.z)).epsilon(1e-4));
        }
    }
    CHECK_FALSE(find_terrain_at(w, 500.0f, 0.0f).has_value());

    // A ball dropped on it comes to rest on the surface and a character stands on it.
    const Entity ball = w.create("Ball");
    scene::set_local_position(w, ball, Vec3(-20.0f, t->height_at(-20.0f, 10.0f) + 3.0f, 10.0f));
    w.add<physics::ColliderComponent>(ball, physics::ColliderComponent::sphere(0.5f));
    w.add<physics::RigidBodyComponent>(ball);
    const Entity hero = w.create("Hero");
    scene::set_local_position(w, hero, Vec3(30.0f, t->height_at(30.0f, -30.0f) + 1.0f, -30.0f));
    w.add<physics::CharacterControllerComponent>(hero);
    w.update_transforms();
    for (int i = 0; i < 240; ++i) {
        pw.step(1.0f / 60.0f);
    }
    const Vec3 b = scene::world_position(w, ball);
    CHECK(b.y > t->height_at(b.x, b.z) + 0.3f);
    CHECK(b.y < t->height_at(b.x, b.z) + 1.2f);
    const Vec3 h = scene::world_position(w, hero);
    CHECK(std::abs(h.y - t->height_at(h.x, h.z)) < 0.2f);
    CHECK(w.get<physics::CharacterControllerComponent>(hero).on_ground);

    // Editing moves the physics surface once the stroke is committed.
    TerrainBrush brush;
    brush.radius = 10.0f;
    TerrainStroke stroke(d);
    stroke.apply(p, brush, 0.0f, 0.0f, 1.0f);
    const f32 edited = t->height_at(10.0f, -5.0f);
    sync_terrain_physics(w);
    pw.sync();
    CHECK(std::abs(pw.raycast(Vec3(10, 100, -5), Vec3(0, -1, 0), 200.0f)->point.y - edited) > 1.0f);
    (void)stroke.finish();
    sync_terrain_physics(w);
    pw.sync();
    CHECK(std::abs(pw.raycast(Vec3(10, 100, -5), Vec3(0, -1, 0), 200.0f)->point.y - edited) < 0.06f);

    // The codec round-trips the component; the height field is rebuilt, not saved.
    w.get<TerrainComponent>(e).layers[2].tiling = 9.0f;
    const auto text = scene::save_scene_to_string(w);
    REQUIRE(text.has_value());
    CHECK(text->find("HeightField") == std::string::npos);
    World loaded;
    register_gameplay_codecs(loaded);
    REQUIRE(scene::load_scene_from_string(loaded, *text).has_value());
    const auto view = loaded.registry().view<TerrainComponent>();
    REQUIRE(view.begin() != view.end());
    const TerrainComponent& back = view.get<TerrainComponent>(*view.begin());
    CHECK(back.data == "t.aeterrain");
    CHECK(back.size == p.size);
    CHECK(back.layers[2].tiling == 9.0f);

#if AE_WITH_SCRIPTING
    {
        scripting::ScriptVM vm(w);
        register_terrain_lua_bindings(vm);
        CHECK(vm.run_string("local h = terrain.height(10, -5); assert(math.abs(h - terrain.height(10, -5)) < 1e-6)").has_value());
        CHECK(vm.run_string("assert(terrain.normal(10, -5).y > 0.2)").has_value());
        CHECK(vm.run_string("assert(terrain.height(900, 0) == nil and terrain.normal(0/0, 0) == nil)").has_value());
    }
#endif

    w.registry().remove<TerrainComponent>(e);
    sync_terrain_physics(w);
    pw.sync();
    CHECK_FALSE(pw.has_body(e));
    terrain_library().clear();
}

#if AE_WITH_SCRIPTING
TEST_CASE("post: the script table reads and writes the active component") {
    World w;
    scripting::ScriptVM vm(w);
    register_post_lua_bindings(vm);
    CHECK(vm.run_string("assert(post.get('fog') == nil and post.set('fog', true) == false)").has_value());
    const Entity e = w.create("Post");
    w.add<PostProcessComponent>(e);
    CHECK(vm.run_string("assert(post.set('fog', true) and post.set('fog_density', 0.5))").has_value());
    CHECK(vm.run_string("assert(post.get('fog') == true and post.get('fog_density') == 0.5)").has_value());
    CHECK(vm.run_string("assert(not post.set('fog', 1) and not post.set('nope', 1) and not post.set('contrast', 0/0))")
              .has_value());
    CHECK(w.try_get<PostProcessComponent>(e)->settings.fog_density == 0.5f);
}
#endif
