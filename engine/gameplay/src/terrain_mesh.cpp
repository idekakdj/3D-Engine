// terrain_mesh.cpp — see terrain_mesh.h.
#include "aether/gameplay/terrain_mesh.h"

#include "aether/core/job_system.h"
#include "aether/gameplay/terrain_edit.h" // terrain_noise

#include <algorithm>
#include <cmath>

namespace aether::gameplay {

TerrainLayout terrain_layout(u32 samples, f32 size) {
    TerrainLayout l;
    const u32 quads_total = samples - 1;
    l.quads  = quads_total >= 512 ? 64u : std::min(32u, quads_total);
    l.chunks = quads_total / l.quads;
    l.lods   = 1;
    for (u32 s = l.quads; s > 4; s /= 2) {
        ++l.lods;
    }
    // About 8 texels per metre, within a budget of 2048^2 texels (4096^2 for big terrains).
    const u32 budget = size > 512.0f ? 4096u : 2048u;
    u32       t      = 32;
    while (t < 256 && t * 2 <= budget / l.chunks && static_cast<f32>(t) < 8.0f * size / static_cast<f32>(l.chunks)) {
        t *= 2;
    }
    l.texture_size = t;
    l.gutter       = std::max(2u, t / 32);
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
    const f32         inner = static_cast<f32>(l.texture_size - 1 - 2 * l.gutter);
    auto uv = [&](u32 i) {
        return (static_cast<f32>(l.gutter) + 0.5f + static_cast<f32>(i) / static_cast<f32>(q) * inner) /
               static_cast<f32>(l.texture_size);
    };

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

// Noise on a rotated lattice: keeps the value-noise grid from showing as squares.
f32 grain_noise(f32 x, f32 z, u32 seed) {
    return terrain_noise(0.8f * x - 0.6f * z, 0.6f * x + 0.8f * z, seed);
}

// Built-in surface detail of layer `l` at (x, z) metres: a colour multiplier around 1.
Vec3 layer_grain(u32 l, f32 x, f32 z, f32 y, f32 tiling) {
    const f32 s = 1.0f / std::max(tiling, 0.25f);
    const f32 broad = grain_noise(x * s * 2.0f, z * s * 2.0f, 11u + l);
    const f32 fine = grain_noise(x * s * 11.0f, z * s * 11.0f, 29u + l);
    const f32 speck = terrain_noise(0.28f * x * s * 27.0f + 0.96f * z * s * 27.0f,
                                    -0.96f * x * s * 27.0f + 0.28f * z * s * 27.0f, 37u + l);
    switch (l) {
    case 0: { // grass: clumps with yellower and darker patches
        const f32 patch = grain_noise(x * s * 0.45f, z * s * 0.45f, 71u);
        return Vec3(1.0f + 0.22f * patch, 1.0f + 0.06f * patch, 1.0f - 0.05f * patch) *
               (1.0f + 0.10f * broad + 0.13f * fine + 0.14f * speck);
    }
    case 1: { // rock: horizontal strata and thin cracks
        const f32 strata = terrain_noise(y * 1.1f + 0.8f * broad, (x + z) * 0.04f, 47u);
        const f32 crack = 1.0f - smooth01(0.0f, 0.22f, std::abs(grain_noise(x * s * 7.0f, z * s * 7.0f, 53u)));
        const f32 mottle = grain_noise(x * 0.55f, z * 0.55f, 59u);
        return Vec3(1.0f + 0.15f * strata + 0.20f * broad + 0.15f * mottle + 0.14f * fine + 0.11f * speck -
                    0.14f * crack);
    }
    case 2: { // dirt: pebbles
        const f32 pebble = smooth01(0.3f, 0.8f, grain_noise(x * s * 8.0f, z * s * 8.0f, 61u));
        return Vec3(1.0f + 0.12f * broad + 0.09f * fine + 0.09f * speck + 0.16f * pebble);
    }
    default: return Vec3(1.0f + 0.06f * broad + 0.05f * fine + 0.05f * speck);
    }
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

u8 byte_of(f32 v) { return static_cast<u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); }

} // namespace

TerrainChunkTextures bake_terrain_chunk(const TerrainData& d, const TerrainComponent& c, const TerrainLayout& l, u32 cx,
                                        u32 cz, u32 texture_size, u32 gutter) {
    const TerrainShapeParams p = shape_params(c);
    TerrainChunkTextures     out;
    out.size       = texture_size;
    out.rough_size = std::max(8u, texture_size / 4);
    out.albedo.resize(static_cast<usize>(texture_size) * texture_size * 4);
    out.roughness.resize(static_cast<usize>(out.rough_size) * out.rough_size * 4);

    const TerrainRect r      = terrain_chunk_rect(l, cx, cz);
    const f32         cell   = terrain_cell_size(d, p);
    const f32         chunk  = cell * static_cast<f32>(l.quads);
    const f32         x0     = static_cast<f32>(r.x0) * cell - p.size * 0.5f;
    const f32         z0     = static_cast<f32>(r.z0) * cell - p.size * 0.5f;
    const f32         metres = chunk / static_cast<f32>(texture_size - 1 - 2 * gutter); // per texel
    const f32         last   = static_cast<f32>(d.samples() - 1);

    // Weights (with the automatic rock) at a position, blended from the four samples around it.
    auto weights_at = [&](f32 x, f32 z, std::array<f32, kTerrainLayers>& w) {
        const f32 u = std::clamp((x + p.size * 0.5f) / cell, 0.0f, last), v = std::clamp((z + p.size * 0.5f) / cell, 0.0f, last);
        const u32 i = std::min(static_cast<u32>(u), d.samples() - 2), j = std::min(static_cast<u32>(v), d.samples() - 2);
        const f32 fx = u - static_cast<f32>(i), fz = v - static_cast<f32>(j);
        const auto a = d.weights(i, j), b = d.weights(i + 1, j), e = d.weights(i, j + 1), f = d.weights(i + 1, j + 1);
        for (u32 k = 0; k < kTerrainLayers; ++k) {
            w[k] = glm::mix(glm::mix(static_cast<f32>(a[k]), static_cast<f32>(b[k]), fx),
                            glm::mix(static_cast<f32>(e[k]), static_cast<f32>(f[k]), fx), fz) /
                   255.0f;
        }
        // Break up the straight sample grid: noisy layer borders.
        f32 total = 0.0f;
        for (u32 k = 0; k < kTerrainLayers; ++k) {
            if (w[k] > 0.0f) {
                w[k] = w[k] * w[k] * std::max(0.05f, 1.0f + 0.8f * terrain_noise(x * 0.9f, z * 0.9f, 83u + k));
            }
            total += w[k];
        }
        for (f32& k : w) {
            k = total > 0.0f ? k / total : 0.0f;
        }
        if (c.auto_rock) {
            const Vec3 n = terrain_normal_at(d, p, x, z);
            const f32  slope = std::acos(std::clamp(n.y, -1.0f, 1.0f)) * kRad2Deg + 4.0f * terrain_noise(x * 0.35f, z * 0.35f, 97u);
            const f32  rock = smooth01(c.rock_angle_deg - 5.0f, c.rock_angle_deg + 5.0f, slope);
            for (f32& k : w) {
                k *= 1.0f - rock;
            }
            w[1] += rock;
        }
    };

    JobSystem::parallel_for(texture_size, 4, [&](u32 ty) {
        const f32 z = z0 + (static_cast<f32>(ty) - static_cast<f32>(gutter)) * metres;
        for (u32 tx = 0; tx < texture_size; ++tx) {
            const f32 x = x0 + (static_cast<f32>(tx) - static_cast<f32>(gutter)) * metres;
            std::array<f32, kTerrainLayers> w{};
            weights_at(x, z, w);
            const f32 y = terrain_height_at(d, p, x, z);
            // Large-scale brightness variation hides the repetition far away.
            const f32 macro = 1.0f + 0.10f * terrain_noise(x * 0.045f, z * 0.045f, 5u) +
                              0.06f * terrain_noise(x * 0.17f, z * 0.17f, 6u);
            Vec3 color(0.0f);
            for (u32 k = 0; k < kTerrainLayers; ++k) {
                if (w[k] <= 0.002f) {
                    continue;
                }
                const TerrainLayer& layer = c.layers[k];
                const f32           scale = 1.0f / std::max(layer.tiling, 0.25f);
                const Vec3 base = d.images()[k].empty()
                                      ? layer.color * layer_grain(k, x, z, y, layer.tiling)
                                      : layer.color * sample_image(d.images()[k], x * scale, z * scale);
                color += w[k] * base;
            }
            color *= macro;
            const usize o   = (static_cast<usize>(ty) * texture_size + tx) * 4;
            out.albedo[o + 0] = byte_of(color.r);
            out.albedo[o + 1] = byte_of(color.g);
            out.albedo[o + 2] = byte_of(color.b);
            out.albedo[o + 3] = 255;
        }
    });

    const f32 step = static_cast<f32>(texture_size) / static_cast<f32>(out.rough_size);
    for (u32 ty = 0; ty < out.rough_size; ++ty) {
        for (u32 tx = 0; tx < out.rough_size; ++tx) {
            const f32 x = x0 + ((static_cast<f32>(tx) + 0.5f) * step - 0.5f - static_cast<f32>(gutter)) * metres;
            const f32 z = z0 + ((static_cast<f32>(ty) + 0.5f) * step - 0.5f - static_cast<f32>(gutter)) * metres;
            std::array<f32, kTerrainLayers> w{};
            weights_at(x, z, w);
            f32 rough = 0.0f;
            for (u32 k = 0; k < kTerrainLayers; ++k) {
                rough += w[k] * c.layers[k].roughness;
            }
            const usize o = (static_cast<usize>(ty) * out.rough_size + tx) * 4;
            out.roughness[o + 0] = 0;
            out.roughness[o + 1] = byte_of(rough);
            out.roughness[o + 2] = 0;
            out.roughness[o + 3] = 255;
        }
    }
    return out;
}

} // namespace aether::gameplay
