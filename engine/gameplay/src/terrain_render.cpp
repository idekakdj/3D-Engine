// terrain_render.cpp — see terrain_render.h.
#include "aether/gameplay/terrain_render.h"

#include "aether/gameplay/terrain_mesh.h"
#include "aether/renderer/instance_flags.h"
#include "aether/renderer/renderer.h"
#include "aether/scene/visibility.h"
#include "aether/scene/world.h"

#include <algorithm>
#include <format>
#include <vector>

namespace aether::gameplay {

namespace {

// Stale textures re-baked per frame (more than one brush touches; settings changes spread out).
constexpr u32 kTexturesPerFrame = 9;

struct Chunk {
    renderer::MeshHandle     mesh;
    renderer::TextureHandle  albedo, roughness;
    renderer::MaterialHandle material;
    std::vector<Submesh>     lods;
    AABB                     bounds{};
    u64                      mesh_revision = 0;
    u64                      texture_revision = 0;
    u64                      settings_hash = 0;
    u64                      texture_bytes = 0, mesh_bytes = 0;
    u32                      lod = 0xFFu;
};

struct Terrain {
    std::shared_ptr<TerrainData> data;
    TerrainLayout                layout{};
    f32                          size = 0.0f, max_height = 0.0f;
    u64                          used = 0; // frame
    std::vector<Chunk>           chunks;
};

u64 hash_settings(const TerrainComponent& c) {
    u64  h = 1469598103934665603ull;
    auto add = [&h](f32 v) {
        u32 bits = 0;
        static_assert(sizeof(bits) == sizeof(v));
        std::copy_n(reinterpret_cast<const char*>(&v), sizeof(v), reinterpret_cast<char*>(&bits));
        h = (h ^ bits) * 1099511628211ull;
    };
    for (const TerrainLayer& l : c.layers) {
        add(l.color.r);
        add(l.color.g);
        add(l.color.b);
        add(l.tiling);
        add(l.roughness);
    }
    add(c.auto_rock ? c.rock_angle_deg : -1.0f);
    return h;
}

} // namespace

struct TerrainRenderer::Impl {
    renderer::Renderer& renderer;
    std::vector<std::unique_ptr<Terrain>> terrains;
    TerrainRenderStats stats;
    u64 frame = 0;

    explicit Impl(renderer::Renderer& r) : renderer(r) {}

    void release_textures(Chunk& c) {
        if (c.material.is_valid()) {
            renderer.release(c.material);
        }
        if (c.albedo.is_valid()) {
            renderer.release(c.albedo);
        }
        if (c.roughness.is_valid()) {
            renderer.release(c.roughness);
        }
        c.material = {};
        c.albedo = {};
        c.roughness = {};
    }
    void release(Terrain& t) {
        for (Chunk& c : t.chunks) {
            release_textures(c);
            if (c.mesh.is_valid()) {
                renderer.release(c.mesh);
            }
        }
        t.chunks.clear();
    }

    void build_mesh(Terrain& t, const TerrainShapeParams& p, u32 cx, u32 cz, Chunk& c) {
        const TerrainChunkMesh m = build_terrain_chunk(*t.data, p, t.layout, cx, cz);
        renderer::MeshUpload   up;
        up.vertices   = m.vertices;
        up.indices    = m.indices;
        up.submeshes  = m.lods;
        up.bounds     = m.bounds;
        up.debug_name = std::format("Terrain.{}.{}", cx, cz);
        const renderer::MeshHandle h = renderer.register_mesh(up);
        if (c.mesh.is_valid()) {
            renderer.release(c.mesh);
        }
        c.mesh       = h;
        c.lods       = m.lods;
        c.bounds     = m.bounds;
        c.mesh_bytes = m.vertices.size() * sizeof(Vertex) + m.indices.size() * sizeof(u32);
        ++stats.meshes_built;
    }

    void build_textures(Terrain& t, const TerrainComponent& component, u32 cx, u32 cz, Chunk& c) {
        // Half resolution while a stroke runs; the end of the stroke re-bakes.
        const bool draft  = t.data->stroke_active;
        const u32  size   = draft ? std::max(32u, t.layout.texture_size / 2) : t.layout.texture_size;
        const u32  gutter = std::max(1u, t.layout.gutter * size / t.layout.texture_size);
        // The mesh UVs assume the full-resolution gutter; scaling size and gutter together keeps
        // them within half a texel.
        const TerrainChunkTextures tex = bake_terrain_chunk(*t.data, component, t.layout, cx, cz, size, gutter);
        renderer::TextureUpload    up;
        up.format     = rhi::Format::RGBA8Srgb;
        up.width      = tex.size;
        up.height     = tex.size;
        up.pixels     = ByteSpan(reinterpret_cast<const byte*>(tex.albedo.data()), tex.albedo.size());
        up.debug_name = std::format("Terrain.Albedo.{}.{}", cx, cz);
        const renderer::TextureHandle albedo = renderer.register_texture(up);
        up.format     = rhi::Format::RGBA8Unorm;
        up.width      = tex.rough_size;
        up.height     = tex.rough_size;
        up.pixels     = ByteSpan(reinterpret_cast<const byte*>(tex.roughness.data()), tex.roughness.size());
        up.debug_name = std::format("Terrain.Roughness.{}.{}", cx, cz);
        const renderer::TextureHandle rough = renderer.register_texture(up);

        renderer::MaterialDesc desc;
        desc.metallic               = 0.0f;
        desc.roughness              = 1.0f;
        desc.base_color_tex         = albedo;
        desc.metallic_roughness_tex = rough;
        desc.debug_name             = "Terrain";
        if (c.material.is_valid()) {
            renderer.update_material(c.material, desc);
        } else {
            c.material = renderer.register_material(desc);
        }
        if (c.albedo.is_valid()) {
            renderer.release(c.albedo);
        }
        if (c.roughness.is_valid()) {
            renderer.release(c.roughness);
        }
        c.albedo        = albedo;
        c.roughness     = rough;
        c.texture_bytes = (tex.albedo.size() + tex.roughness.size()) * 4 / 3;
        ++stats.textures_built;
    }

    Terrain& find(const std::shared_ptr<TerrainData>& data, const TerrainShapeParams& p) {
        for (const auto& t : terrains) {
            if (t->data == data && t->size == p.size && t->max_height == p.max_height && t->used != frame) {
                return *t;
            }
        }
        auto t        = std::make_unique<Terrain>();
        t->data       = data;
        t->size       = p.size;
        t->max_height = p.max_height;
        t->layout     = terrain_layout(data->samples(), p.size);
        t->chunks.resize(static_cast<usize>(t->layout.chunks) * t->layout.chunks);
        terrains.push_back(std::move(t));
        return *terrains.back();
    }
};

TerrainRenderer::TerrainRenderer(renderer::Renderer& renderer) : impl_(std::make_unique<Impl>(renderer)) {}
TerrainRenderer::~TerrainRenderer() { clear(); }

void TerrainRenderer::clear() {
    for (const auto& t : impl_->terrains) {
        impl_->release(*t);
    }
    impl_->terrains.clear();
}

const TerrainRenderStats& TerrainRenderer::stats() const { return impl_->stats; }

void TerrainRenderer::extract(const World& world, const std::function<Mat4(Entity)>& world_matrix,
                              renderer::RenderScene& out) {
    Impl& im                = *impl_;
    im.stats.chunks         = 0;
    im.stats.triangles      = 0;
    im.stats.meshes_built   = 0;
    im.stats.textures_built = 0;
    ++im.frame;
    for (const auto [e, component] : world.registry().view<const TerrainComponent>().each()) {
        if (!scene::is_visible_in_hierarchy(world, e)) {
            continue;
        }
        const std::shared_ptr<TerrainData> data = terrain_library().get(component.data);
        if (!data) {
            continue;
        }
        const TerrainShapeParams p = shape_params(component);
        Terrain&                 t = im.find(data, p);
        t.used                     = im.frame;
        const u64  settings        = hash_settings(component);
        const Vec3 origin(world_matrix(e)[3]); // translation only
        const Mat4 transform = glm::translate(Mat4(1.0f), origin);
        const f32  base      = terrain_lod_base(t.layout, p.size);
        u32        stale     = 0;
        for (u32 cz = 0; cz < t.layout.chunks; ++cz) {
            for (u32 cx = 0; cx < t.layout.chunks; ++cx) {
                Chunk&            c = t.chunks[static_cast<usize>(cz) * t.layout.chunks + cx];
                const TerrainRect r = terrain_chunk_rect(t.layout, cx, cz);
                const u64 height_rev = data->height_revision(r), paint_rev = data->paint_revision(r);
                // While a stroke runs only painting re-bakes textures (sculpting updates the
                // meshes at once; the automatic rock follows when the button is released).
                const u64 visual_rev = data->stroke_active ? paint_rev : std::max(height_rev, paint_rev);
                if (!c.mesh.is_valid() || c.mesh_revision < height_rev) {
                    im.build_mesh(t, p, cx, cz, c);
                    c.mesh_revision = height_rev;
                }
                const bool missing = !c.material.is_valid();
                if ((missing || c.texture_revision < visual_rev || c.settings_hash != settings) &&
                    (missing || stale++ < kTexturesPerFrame)) {
                    im.build_textures(t, component, cx, cz, c);
                    c.texture_revision = visual_rev;
                    c.settings_hash    = settings;
                }
                if (!c.mesh.is_valid() || !c.material.is_valid()) {
                    continue;
                }
                AABB box = c.bounds;
                box.min += origin;
                box.max += origin;
                c.lod = select_terrain_lod(distance_to_aabb(box, out.view.camera_position), base,
                                           static_cast<u32>(c.lods.size()), c.lod);
                renderer::RenderMeshInstance inst;
                inst.mesh         = c.mesh;
                inst.material     = c.material;
                inst.submesh      = c.lod;
                inst.transform    = transform;
                inst.world_bounds = box;
                inst.flags        = component.cast_shadows ? renderer::instance_flags::kCastShadow : 0u;
                inst.user_id      = static_cast<u32>(entt::to_entity(e)) + 1u;
                out.instances.push_back(inst);
                ++im.stats.chunks;
                im.stats.triangles += c.lods[c.lod].index_count / 3;
            }
        }
    }
    // Terrains that disappeared (deleted, hidden, another scene) free their GPU resources.
    std::erase_if(im.terrains, [&](const std::unique_ptr<Terrain>& t) {
        if (t->used + 2 > im.frame) {
            return false;
        }
        im.release(*t);
        return true;
    });
    im.stats.texture_bytes = 0;
    im.stats.mesh_bytes    = 0;
    for (const auto& t : im.terrains) {
        for (const Chunk& c : t->chunks) {
            im.stats.texture_bytes += c.texture_bytes;
            im.stats.mesh_bytes += c.mesh_bytes;
        }
    }
}

} // namespace aether::gameplay
