// terrain_render.cpp — see terrain_render.h.
#include "aether/gameplay/terrain_render.h"

#include "aether/gameplay/terrain_mesh.h"
#include "aether/renderer/instance_flags.h"
#include "aether/renderer/renderer.h"
#include "aether/scene/visibility.h"
#include "aether/scene/world.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <format>
#include <vector>

namespace aether::gameplay {

namespace {

// Stale weight maps re-baked per frame (a brush touches a handful; settings changes spread out).
constexpr u32 kWeightsPerFrame = 32;

struct Chunk {
    renderer::MeshHandle     mesh;
    renderer::TextureHandle  weights;
    renderer::MaterialHandle material;
    std::vector<Submesh>     lods;
    AABB                     bounds{};
    u64                      mesh_revision = 0;
    u64                      weights_revision = 0;
    u64                      bake_hash = 0;     // settings the weight map depends on
    u64                      material_hash = 0; // settings the material depends on
    u64                      texture_bytes = 0, mesh_bytes = 0;
    u32                      lod = 0xFFu;
};

// Tiling layer textures (shared by all terrains without layer images).
struct Layers {
    renderer::TextureHandle         texture;
    std::array<f32, kTerrainLayers> scale{};
    std::array<Vec3, kTerrainLayers> mean{};
    u64                             bytes = 0;
};

struct Terrain {
    std::shared_ptr<TerrainData> data;
    TerrainLayout                layout{};
    f32                          size = 0.0f, max_height = 0.0f;
    u64                          used = 0; // frame
    std::vector<Chunk>           chunks;
    Layers                       own;              // only with layer images
    u64                          images_hash = 0;  // 0 = no images (the built-in layers)
    u64                          images_revision = 0;
};

struct Hash {
    u64  value = 1469598103934665603ull;
    void add(u64 v) { value = (value ^ v) * 1099511628211ull; }
    void add(f32 v) { add(static_cast<u64>(std::bit_cast<u32>(v))); }
};

u64 hash_bake(const TerrainComponent& c) {
    Hash h;
    h.add(c.auto_rock ? c.rock_angle_deg : -1.0f);
    return h.value;
}

u64 hash_material(const TerrainComponent& c, u64 images) {
    Hash h;
    for (const TerrainLayer& l : c.layers) {
        h.add(l.color.r);
        h.add(l.color.g);
        h.add(l.color.b);
        h.add(l.tiling);
        h.add(l.roughness);
    }
    h.add(images);
    return h.value;
}

f32 linear_of(f32 s) { return s <= 0.04045f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f); }

} // namespace

struct TerrainRenderer::Impl {
    renderer::Renderer& renderer;
    std::vector<std::unique_ptr<Terrain>> terrains;
    TerrainRenderStats stats;
    u64 frame = 0;

    Layers                  builtin;
    renderer::TextureHandle noise;

    explicit Impl(renderer::Renderer& r) : renderer(r) {}

    Layers make_layers(const std::array<TerrainImage, kTerrainLayers>& images) {
        const TerrainLayerArray a = build_terrain_layers(images);
        renderer::TextureUpload up;
        up.format       = rhi::Format::RGBA8Srgb;
        up.width        = a.size;
        up.height       = a.size;
        up.array_layers = kTerrainLayers;
        up.pixels       = ByteSpan(reinterpret_cast<const byte*>(a.pixels.data()), a.pixels.size());
        up.debug_name   = "Terrain.Layers";
        Layers l;
        l.texture = renderer.register_texture(up);
        l.scale   = a.scale;
        l.mean    = a.mean;
        l.bytes   = a.pixels.size() * 4 / 3;
        ++stats.textures_built;
        return l;
    }

    // The layer textures of `t`, rebuilt when its images change.
    const Layers& layers_of(Terrain& t) {
        if (const u64 rev = t.data->revision(); rev != t.images_revision) {
            t.images_revision = rev;
            Hash h;
            bool any = false;
            for (const TerrainImage& image : t.data->images()) {
                any = any || !image.empty();
                h.add(static_cast<u64>(image.size()));
                for (const u8 b : image) {
                    h.add(static_cast<u64>(b));
                }
            }
            const u64 hash = any ? h.value : 0;
            if (hash != t.images_hash) {
                t.images_hash = hash;
                if (t.own.texture.is_valid()) {
                    renderer.release(t.own.texture);
                }
                t.own = hash != 0 ? make_layers(t.data->images()) : Layers{};
            }
        }
        if (t.images_hash != 0) {
            return t.own;
        }
        if (!builtin.texture.is_valid()) {
            builtin = make_layers({});
        }
        return builtin;
    }

    renderer::TextureHandle noise_texture() {
        if (!noise.is_valid()) {
            const std::vector<u8>   pixels = build_terrain_noise();
            renderer::TextureUpload up;
            up.format     = rhi::Format::RGBA8Unorm;
            up.width      = kTerrainNoiseSize;
            up.height     = kTerrainNoiseSize;
            up.pixels     = ByteSpan(reinterpret_cast<const byte*>(pixels.data()), pixels.size());
            up.debug_name = "Terrain.Noise";
            noise         = renderer.register_texture(up);
        }
        return noise;
    }

    void release_textures(Chunk& c) {
        if (c.material.is_valid()) {
            renderer.release(c.material);
        }
        if (c.weights.is_valid()) {
            renderer.release(c.weights);
        }
        c.material = {};
        c.weights  = {};
    }
    void release(Terrain& t) {
        for (Chunk& c : t.chunks) {
            release_textures(c);
            if (c.mesh.is_valid()) {
                renderer.release(c.mesh);
            }
        }
        t.chunks.clear();
        if (t.own.texture.is_valid()) {
            renderer.release(t.own.texture);
            t.own = {};
        }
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

    void build_weights(Terrain& t, const TerrainComponent& component, u32 cx, u32 cz, Chunk& c) {
        const std::vector<u8>   pixels = bake_terrain_weights(*t.data, component, t.layout, cx, cz);
        renderer::TextureUpload up;
        up.format        = rhi::Format::RGBA8Unorm;
        up.width         = t.layout.quads + 1;
        up.height        = up.width;
        up.generate_mips = false; // sampled at mip 0: the map is one texel per height sample
        up.pixels        = ByteSpan(reinterpret_cast<const byte*>(pixels.data()), pixels.size());
        up.debug_name    = std::format("Terrain.Weights.{}.{}", cx, cz);
        const renderer::TextureHandle weights = renderer.register_texture(up);
        if (c.weights.is_valid()) {
            renderer.release(c.weights);
        }
        c.weights       = weights;
        c.texture_bytes = pixels.size();
        ++stats.textures_built;
    }

    void update_material(const Terrain& t, const TerrainComponent& component, const Layers& layers, Chunk& c) {
        renderer::TerrainSurface s;
        s.weights = c.weights;
        s.layers  = layers.texture;
        s.noise   = noise_texture();
        for (u32 k = 0; k < kTerrainLayers; ++k) {
            const TerrainLayer& l = component.layers[k];
            const Vec3 color(linear_of(l.color.r), linear_of(l.color.g), linear_of(l.color.b));
            s.tint[k]     = Vec4(color * layers.scale[k], l.roughness);
            s.average[k]  = color * layers.mean[k];
            s.inv_tiling[static_cast<int>(k)] = 1.0f / std::max(l.tiling, 0.25f);
        }
        const f32 row = static_cast<f32>(t.layout.quads + 1);
        s.weight_uv   = Vec2(static_cast<f32>(t.layout.quads) / row, 0.5f / row);

        renderer::MaterialDesc desc;
        desc.metallic   = 0.0f;
        desc.roughness  = 1.0f;
        desc.terrain    = s;
        desc.debug_name = "Terrain";
        if (c.material.is_valid()) {
            renderer.update_material(c.material, desc);
        } else {
            c.material = renderer.register_material(desc);
        }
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
    for (renderer::TextureHandle* h : { &impl_->builtin.texture, &impl_->noise }) {
        if (h->is_valid()) {
            impl_->renderer.release(*h);
            *h = {};
        }
    }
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
        const Layers& layers      = im.layers_of(t);
        const u64     bake        = hash_bake(component);
        const u64     material    = hash_material(component, t.images_hash);
        const Vec3 origin(world_matrix(e)[3]); // translation only
        const Mat4 transform = glm::translate(Mat4(1.0f), origin);
        const f32  base      = terrain_lod_base(t.layout, p.size);
        u32        stale     = 0;
        for (u32 cz = 0; cz < t.layout.chunks; ++cz) {
            for (u32 cx = 0; cx < t.layout.chunks; ++cx) {
                Chunk&            c = t.chunks[static_cast<usize>(cz) * t.layout.chunks + cx];
                const TerrainRect r = terrain_chunk_rect(t.layout, cx, cz);
                const u64 height_rev = data->height_revision(r), paint_rev = data->paint_revision(r);
                // The automatic rock depends on the heights; the painted weights do not.
                const u64 visual_rev = component.auto_rock ? std::max(height_rev, paint_rev) : paint_rev;
                if (!c.mesh.is_valid() || c.mesh_revision < height_rev) {
                    im.build_mesh(t, p, cx, cz, c);
                    c.mesh_revision = height_rev;
                }
                const bool missing = !c.weights.is_valid();
                bool       rebind  = !c.material.is_valid() || c.material_hash != material;
                if ((missing || c.weights_revision < visual_rev || c.bake_hash != bake) &&
                    (missing || stale++ < kWeightsPerFrame)) {
                    im.build_weights(t, component, cx, cz, c);
                    c.weights_revision = visual_rev;
                    c.bake_hash        = bake;
                    rebind             = true;
                }
                if (rebind && c.weights.is_valid()) {
                    im.update_material(t, component, layers, c);
                    c.material_hash = material;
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
    im.stats.mesh_bytes    = 0;
    im.stats.texture_bytes = im.builtin.bytes + (im.noise.is_valid() ? kTerrainNoiseSize * kTerrainNoiseSize * 4 : 0);
    for (const auto& t : im.terrains) {
        im.stats.texture_bytes += t->own.bytes;
        for (const Chunk& c : t->chunks) {
            im.stats.texture_bytes += c.texture_bytes;
            im.stats.mesh_bytes += c.mesh_bytes;
        }
    }
}

} // namespace aether::gameplay
