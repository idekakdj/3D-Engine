// terrain_mesh.cpp — see terrain_mesh.h.
#include "aether/gameplay/terrain_mesh.h"

#include "aether/core/job_system.h"
#include "aether/gameplay/terrain_edit.h" // terrain_noise

#include <algorithm>
#include <cmath>

namespace aether::gameplay {

TerrainLayout terrain_layout(u32 samples, f32 /*size*/) {
    TerrainLayout l;
    const u32 quads_total = samples - 1;
    l.quads  = quads_total >= 512 ? 64u : std::min(32u, quads_total);
    l.chunks = quads_total / l.quads;
    l.lods   = 1;
    for (u32 s = l.quads; s > 4; s /= 2) {
        ++l.lods;
    }
    return l;
}

TerrainRect terrain_chunk_rect(const TerrainLayout& l, u32 cx, u32 cz) {
    const i32 q = static_cast<i32>(l.quads);
    return TerrainRect{ static_cast<i32>(cx) * q, static_cast<i32>(cz) * q, static_cast<i32>(cx + 1) * q,
                        static_cast<i32>(cz + 1) * q };
}

TerrainChunkMesh build_terrain_chunk(const TerrainData& d, const TerrainShapeParams& p, const TerrainLayout& l, u32 cx,
                                     u32 cz) {
    TerrainChunkMesh  m;
    const TerrainRect r    = terrain_chunk_rect(l, cx, cz);
    const u32         q    = l.quads;
    const u32         row  = q + 1;
    const f32         cell = terrain_cell_size(d, p);
    const f32         half = p.size * 0.5f;
    auto uv = [&](u32 i) { return static_cast<f32>(i) / static_cast<f32>(q); };

    m.vertices.reserve(static_cast<usize>(row) * row + 4 * row);
    for (u32 j = 0; j <= q; ++j) {
        for (u32 i = 0; i <= q; ++i) {
            const u32 sx = static_cast<u32>(r.x0) + i, sz = static_cast<u32>(r.z0) + j;
            Vertex    v;
            v.position = Vec3(static_cast<f32>(sx) * cell - half, terrain_height_value(d.height(sx, sz), p.max_height),
                              static_cast<f32>(sz) * cell - half);
            v.normal   = terrain_sample_normal(d, p, sx, sz);
            const Vec3 t = glm::normalize(Vec3(1.0f, 0.0f, 0.0f) - v.normal * v.normal.x);
            v.tangent  = Vec4(t, 1.0f);
            v.uv0      = Vec2(uv(i), uv(j));
            m.vertices.push_back(v);
        }
    }
    m.bounds.min = m.bounds.max = m.vertices.front().position;
    for (const Vertex& v : m.vertices) {
        m.bounds.expand(v.position);
    }

    // The four edges as grid indices, walked so that the skirt faces outward.
    const auto edge = [&](u32 side, u32 k) -> u32 {
        switch (side) {
        case 0: return k;                     // -Z edge, +X direction
        case 1: return k * row + q;           // +X edge, +Z direction
        case 2: return q * row + (q - k);     // +Z edge, -X direction
        default: return (q - k) * row;        // -X edge, -Z direction
        }
    };
    // Skirt depth: twice the largest gap between an edge and any of its coarser versions (the
    // neighbouring chunk shares the edge samples, so it computes the same value for that edge).
    f32 error = 0.0f;
    for (u32 side = 0; side < 4; ++side) {
        for (u32 level = 1; level < l.lods; ++level) {
            const u32 s = 1u << level;
            for (u32 k = 0; k <= q; ++k) {
                const u32 a = k / s * s, b = std::min(a + s, q);
                const f32 t = b > a ? static_cast<f32>(k - a) / static_cast<f32>(b - a) : 0.0f;
                const f32 coarse = glm::mix(m.vertices[edge(side, a)].position.y, m.vertices[edge(side, b)].position.y, t);
                error            = std::max(error, std::abs(coarse - m.vertices[edge(side, k)].position.y));
            }
        }
    }
    m.skirt_depth = 2.0f * error + 0.05f;
    const u32 skirt_first = static_cast<u32>(m.vertices.size());
    for (u32 side = 0; side < 4; ++side) {
        for (u32 k = 0; k <= q; ++k) {
            Vertex v = m.vertices[edge(side, k)];
            v.position.y -= m.skirt_depth;
            m.vertices.push_back(v);
        }
    }
    m.bounds.min.y -= m.skirt_depth;

    for (u32 level = 0; level < l.lods; ++level) {
        const u32 s = 1u << level;
        Submesh   sm;
        sm.first_index = static_cast<u32>(m.indices.size());
        for (u32 j = 0; j < q; j += s) {
            for (u32 i = 0; i < q; i += s) {
                const u32 a = j * row + i, b = (j + s) * row + i, c = (j + s) * row + i + s, e = j * row + i + s;
                m.indices.insert(m.indices.end(), { a, b, c, a, c, e }); // diagonal (0,0)-(1,1)
            }
        }
        for (u32 side = 0; side < 4; ++side) {
            for (u32 k = 0; k < q; k += s) {
                const u32 a = edge(side, k), b = edge(side, k + s);
                const u32 la = skirt_first + side * row + k, lb = skirt_first + side * row + k + s;
                m.indices.insert(m.indices.end(), { a, b, lb, a, lb, la });
            }
        }
        sm.index_count = static_cast<u32>(m.indices.size()) - sm.first_index;
        sm.bounds      = m.bounds;
        m.lods.push_back(sm);
    }
    return m;
}

f32 distance_to_aabb(const AABB& box, const Vec3& point) {
    return glm::length(glm::max(glm::max(box.min - point, point - box.max), Vec3(0.0f)));
}

u32 select_terrain_lod(f32 distance, f32 base, u32 lods, u32 current) {
    auto level_of = [&](f32 d) {
        u32 level = 0;
        for (f32 limit = base; level + 1 < lods && d >= limit; limit *= 2.0f) {
            ++level;
        }
        return level;
    };
    const u32 wanted = level_of(distance);
    if (current >= lods || wanted == current) {
        return wanted;
    }
    if (wanted > current) { // coarser only once clearly past the limit
        return std::max(current, level_of(distance / 1.15f));
    }
    return std::min(current, level_of(distance * 1.15f));
}

f32 terrain_lod_base(const TerrainLayout& l, f32 size) {
    return std::max(48.0f, 1.75f * size / static_cast<f32>(l.chunks));
}

namespace {

f32 smooth01(f32 a, f32 b, f32 v) {
    const f32 t = std::clamp((v - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Value noise on a lattice that repeats after `period` cells, in [-1, 1].
f32 tile_noise(f32 u, f32 v, u32 period, u32 seed) {
    const f32 x = u * static_cast<f32>(period), y = v * static_cast<f32>(period);
    const f32 fx = std::floor(x), fy = std::floor(y);
    const auto lattice = [&](i32 i, i32 j) {
        const i32 p = static_cast<i32>(period);
        u32       h = static_cast<u32>((i % p + p) % p) * 374761393u + static_cast<u32>((j % p + p) % p) * 668265263u +
                seed * 2246822519u;
        h = (h ^ (h >> 13)) * 1274126177u;
        return static_cast<f32>((h ^ (h >> 16)) & 0xFFFFFFu) / 8388607.5f - 1.0f;
    };
    const i32 i = static_cast<i32>(fx), j = static_cast<i32>(fy);
    const f32 tx = smooth01(0.0f, 1.0f, x - fx), ty = smooth01(0.0f, 1.0f, y - fy);
    return glm::mix(glm::mix(lattice(i, j), lattice(i + 1, j), tx), glm::mix(lattice(i, j + 1), lattice(i + 1, j + 1), tx),
                    ty);
}

// Built-in surface detail of layer `l` at (u, v) of one repeat: a colour multiplier around 1. The
// lattice is bent by low-frequency noise so that it does not read as squares.
Vec3 layer_grain(u32 l, f32 u, f32 v) {
    const f32 bu = u + 0.035f * tile_noise(u, v, 6, 101u + l), bv = v + 0.035f * tile_noise(u, v, 6, 131u + l);
    const f32 broad = tile_noise(bu, bv, 4, 11u + l);
    const f32 fine = tile_noise(bu, bv, 19, 29u + l);
    const f32 speck = tile_noise(bu, bv, 53, 37u + l);
    const f32 micro = tile_noise(u, v, 128, 41u + l);
    switch (l) {
    case 0: { // grass: clumps with yellower and darker patches
        const f32 patch = tile_noise(bu, bv, 3, 71u);
        return Vec3(1.0f + 0.16f * patch, 1.0f + 0.05f * patch, 1.0f - 0.04f * patch) *
               (1.0f + 0.08f * broad + 0.12f * fine + 0.14f * speck + 0.10f * micro);
    }
    case 1: { // rock: horizontal strata and thin cracks
        const f32 strata = tile_noise(bu * 0.5f, bv, 14, 47u);
        const f32 crack = 1.0f - smooth01(0.0f, 0.22f, std::abs(tile_noise(bu, bv, 11, 53u)));
        return Vec3(1.0f + 0.10f * strata + 0.18f * broad + 0.14f * fine + 0.10f * speck + 0.07f * micro -
                    0.16f * crack);
    }
    case 2: { // dirt: pebbles
        const f32 pebble = smooth01(0.3f, 0.8f, tile_noise(bu, bv, 17, 61u));
        return Vec3(1.0f + 0.10f * broad + 0.08f * fine + 0.09f * speck + 0.07f * micro + 0.20f * pebble);
    }
    default: return Vec3(1.0f + 0.05f * broad + 0.05f * fine + 0.05f * speck + 0.06f * micro);
    }
}

u8 byte_of(f32 v) { return static_cast<u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); }

f32 linear_of(f32 s) { return s <= 0.04045f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f); }

// The grain of layer k at half brightness, kTerrainGrainSize^2 RGBA8 (computed once).
const std::vector<u8>& grain_texture(u32 k) {
    static std::array<std::vector<u8>, kTerrainLayers> cache; // main thread only
    std::vector<u8>& t = cache[k];
    if (t.empty()) {
        const u32 n = kTerrainGrainSize;
        t.resize(static_cast<usize>(n) * n * 4);
        JobSystem::parallel_for(n, 4, [&](u32 y) {
            for (u32 x = 0; x < n; ++x) {
                const Vec3  c = 0.5f * layer_grain(k, (static_cast<f32>(x) + 0.5f) / static_cast<f32>(n),
                                                   (static_cast<f32>(y) + 0.5f) / static_cast<f32>(n));
                const usize o = (static_cast<usize>(y) * n + x) * 4;
                t[o + 0]      = byte_of(c.r);
                t[o + 1]      = byte_of(c.g);
                t[o + 2]      = byte_of(c.b);
                t[o + 3]      = 255;
            }
        });
    }
    return t;
}

Vec3 sample_image(const TerrainImage& image, f32 u, f32 v) {
    const f32 n = static_cast<f32>(kTerrainImageSize);
    const f32 x = (u - std::floor(u)) * n - 0.5f, y = (v - std::floor(v)) * n - 0.5f;
    const f32 fx = x - std::floor(x), fy = y - std::floor(y);
    auto texel = [&](i32 i, i32 j) {
        const u32   a = static_cast<u32>(i + static_cast<i32>(kTerrainImageSize)) % kTerrainImageSize;
        const u32   b = static_cast<u32>(j + static_cast<i32>(kTerrainImageSize)) % kTerrainImageSize;
        const usize o = (static_cast<usize>(b) * kTerrainImageSize + a) * 3;
        return Vec3(image[o], image[o + 1], image[o + 2]) / 255.0f;
    };
    const i32 ix = static_cast<i32>(std::floor(x)), iy = static_cast<i32>(std::floor(y));
    return glm::mix(glm::mix(texel(ix, iy), texel(ix + 1, iy), fx), glm::mix(texel(ix, iy + 1), texel(ix + 1, iy + 1), fx), fy);
}

} // namespace

std::vector<u8> bake_terrain_weights(const TerrainData& d, const TerrainComponent& c, const TerrainLayout& l, u32 cx,
                                     u32 cz) {
    const TerrainShapeParams p    = shape_params(c);
    const TerrainRect        r    = terrain_chunk_rect(l, cx, cz);
    const u32                row  = l.quads + 1;
    const f32                cell = terrain_cell_size(d, p);
    std::vector<u8>          out(static_cast<usize>(row) * row * 4);
    for (u32 j = 0; j < row; ++j) {
        for (u32 i = 0; i < row; ++i) {
            const u32 sx = static_cast<u32>(r.x0) + i, sz = static_cast<u32>(r.z0) + j;
            const auto w = d.weights(sx, sz);
            const usize o = (static_cast<usize>(j) * row + i) * 4;
            f32 rock = 0.0f;
            if (c.auto_rock) {
                const f32 x = static_cast<f32>(sx) * cell - p.size * 0.5f, z = static_cast<f32>(sz) * cell - p.size * 0.5f;
                const Vec3 n = terrain_sample_normal(d, p, sx, sz);
                const f32 slope = std::acos(std::clamp(n.y, -1.0f, 1.0f)) * kRad2Deg +
                                  4.0f * terrain_noise(x * 0.35f, z * 0.35f, 97u);
                rock = smooth01(c.rock_angle_deg - 5.0f, c.rock_angle_deg + 5.0f, slope);
            }
            for (u32 k = 0; k < kTerrainLayers; ++k) {
                out[o + k] = byte_of(static_cast<f32>(w[k]) / 255.0f * (1.0f - rock) + (k == 1 ? rock : 0.0f));
            }
        }
    }
    return out;
}

TerrainLayerArray build_terrain_layers(const std::array<TerrainImage, kTerrainLayers>& images) {
    TerrainLayerArray out;
    bool              grain = false;
    for (const TerrainImage& i : images) {
        grain = grain || i.size() != static_cast<usize>(kTerrainImageSize) * kTerrainImageSize * 3;
    }
    const u32 n = grain ? kTerrainGrainSize : kTerrainImageSize;
    out.size    = n;
    const usize layer_bytes = static_cast<usize>(n) * n * 4;
    out.pixels.resize(layer_bytes * kTerrainLayers);
    std::array<f32, 256> lut{};
    for (u32 i = 0; i < 256; ++i) {
        lut[i] = linear_of(static_cast<f32>(i) / 255.0f);
    }
    for (u32 k = 0; k < kTerrainLayers; ++k) {
        u8*        dst = out.pixels.data() + layer_bytes * k;
        const bool image = images[k].size() == static_cast<usize>(kTerrainImageSize) * kTerrainImageSize * 3;
        if (!image) {
            const std::vector<u8>& g = grain_texture(k);
            std::copy(g.begin(), g.end(), dst);
            out.scale[k] = 1.0f / linear_of(0.5f);
        } else {
            out.scale[k] = 1.0f;
            JobSystem::parallel_for(n, 8, [&](u32 y) {
                for (u32 x = 0; x < n; ++x) {
                    const Vec3 v = sample_image(images[k], (static_cast<f32>(x) + 0.5f) / static_cast<f32>(n),
                                                (static_cast<f32>(y) + 0.5f) / static_cast<f32>(n));
                    u8* t = dst + (static_cast<usize>(y) * n + x) * 4;
                    t[0]  = byte_of(v.r);
                    t[1]  = byte_of(v.g);
                    t[2]  = byte_of(v.b);
                    t[3]  = 255;
                }
            });
        }
        Vec3 sum(0.0f);
        for (usize o = 0; o < layer_bytes; o += 4) {
            sum += Vec3(lut[dst[o]], lut[dst[o + 1]], lut[dst[o + 2]]);
        }
        out.mean[k] = sum * (out.scale[k] / static_cast<f32>(n * n));
    }
    return out;
}

std::vector<u8> build_terrain_noise() {
    const u32       n = kTerrainNoiseSize;
    std::vector<u8> out(static_cast<usize>(n) * n * 4);
    for (u32 y = 0; y < n; ++y) {
        for (u32 x = 0; x < n; ++x) {
            const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(n),
                      v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(n);
            for (u32 k = 0; k < 4; ++k) {
                out[(static_cast<usize>(y) * n + x) * 4 + k] = byte_of(0.5f + 0.5f * tile_noise(u, v, 32, 83u + k));
            }
        }
    }
    return out;
}

} // namespace aether::gameplay
