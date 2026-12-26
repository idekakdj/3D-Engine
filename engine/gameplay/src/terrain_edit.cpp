// terrain_edit.cpp — see terrain_edit.h.
#include "aether/gameplay/terrain_edit.h"

#include <algorithm>
#include <cmath>

namespace aether::gameplay {

namespace {

f32 lattice(i32 x, i32 z, u32 seed) {
    u32 h = static_cast<u32>(x) * 0x27d4eb2du ^ static_cast<u32>(z) * 0x165667b1u ^ seed * 0x9e3779b9u;
    h ^= h >> 15;
    h *= 0x2c1b3c6du;
    h ^= h >> 12;
    h *= 0x297a2d39u;
    h ^= h >> 15;
    return static_cast<f32>(h >> 8) * (2.0f / 16777215.0f) - 1.0f;
}

u16 to_height(f32 value) { return static_cast<u16>(std::clamp(std::lround(value), 0l, 65535l)); }

// Raises `layer` by `amount` (0..255 units), taking it from the others in proportion.
void add_weight(std::array<u8, kTerrainLayers>& w, u32 layer, i32 amount) {
    const i32 target = std::min(255, static_cast<i32>(w[layer]) + amount);
    const i32 others = 255 - static_cast<i32>(w[layer]);
    const i32 rest   = 255 - target;
    i32       used   = 0;
    for (u32 l = 0; l < kTerrainLayers; ++l) {
        if (l != layer) {
            w[l] = static_cast<u8>(others > 0 ? static_cast<i32>(w[l]) * rest / others : 0);
            used += w[l];
        }
    }
    w[layer] = static_cast<u8>(255 - used); // rounding goes to the painted layer
}

} // namespace

f32 terrain_noise(f32 x, f32 z, u32 seed) {
    const f32 fx = std::floor(x), fz = std::floor(z);
    const i32 ix = static_cast<i32>(fx), iz = static_cast<i32>(fz);
    f32       u = x - fx, v = z - fz;
    u           = u * u * (3.0f - 2.0f * u);
    v           = v * v * (3.0f - 2.0f * v);
    const f32 a = glm::mix(lattice(ix, iz, seed), lattice(ix + 1, iz, seed), u);
    const f32 b = glm::mix(lattice(ix, iz + 1, seed), lattice(ix + 1, iz + 1, seed), u);
    return glm::mix(a, b, v);
}

f32 terrain_fbm(f32 x, f32 z, u32 seed, u32 octaves) {
    f32 sum = 0.0f, amp = 1.0f, total = 0.0f;
    for (u32 o = 0; o < octaves; ++o) {
        sum += amp * terrain_noise(x, z, seed + o * 101u);
        total += amp;
        amp *= 0.5f;
        x = x * 2.03f + 17.1f;
        z = z * 2.03f + 9.7f;
    }
    return total > 0.0f ? sum / total : 0.0f;
}

f32 terrain_brush_weight(f32 distance, f32 radius, f32 falloff) {
    if (!(radius > 0.0f) || distance >= radius) {
        return 0.0f;
    }
    const f32 inner = radius * (1.0f - std::clamp(falloff, 0.0f, 1.0f));
    if (distance <= inner) {
        return 1.0f;
    }
    const f32 t = (radius - distance) / (radius - inner);
    return t * t * (3.0f - 2.0f * t);
}

TerrainRect apply_terrain_brush(TerrainData& d, const TerrainShapeParams& p, const TerrainBrush& b, f32 x, f32 z,
                                f32 seconds) {
    const f32 cell = terrain_cell_size(d, p);
    const i32 last = static_cast<i32>(d.samples()) - 1;
    const f32 half = p.size * 0.5f;
    if (!std::isfinite(x) || !std::isfinite(z) || !(b.radius > 0.0f) || !(seconds > 0.0f)) {
        return {};
    }
    TerrainRect r;
    r.x0 = std::max(0, static_cast<i32>(std::ceil((x - b.radius + half) / cell)));
    r.z0 = std::max(0, static_cast<i32>(std::ceil((z - b.radius + half) / cell)));
    r.x1 = std::min(last, static_cast<i32>(std::floor((x + b.radius + half) / cell)));
    r.z1 = std::min(last, static_cast<i32>(std::floor((z + b.radius + half) / cell)));
    if (r.empty()) {
        return {};
    }
    const f32 units    = 65535.0f / p.max_height; // height units per metre
    const f32 strength = std::clamp(b.strength, 0.0f, 1.0f);
    auto      weight   = [&](i32 i, i32 j) {
        const f32 dx = static_cast<f32>(i) * cell - half - x;
        const f32 dz = static_cast<f32>(j) * cell - half - z;
        return terrain_brush_weight(std::sqrt(dx * dx + dz * dz), b.radius, b.falloff);
    };
    auto for_each = [&](auto&& fn) {
        for (i32 j = r.z0; j <= r.z1; ++j) {
            for (i32 i = r.x0; i <= r.x1; ++i) {
                if (const f32 w = weight(i, j); w > 0.0f) {
                    fn(static_cast<u32>(i), static_cast<u32>(j), w);
                }
            }
        }
    };

    switch (b.mode) {
    case TerrainBrushMode::Raise:
    case TerrainBrushMode::Lower: {
        const f32 sign = (b.mode == TerrainBrushMode::Lower) != b.invert ? -1.0f : 1.0f;
        const f32 step = sign * strength * 12.0f * seconds * units; // 6 m/s at half strength
        for_each([&](u32 i, u32 j, f32 w) { d.set_height(i, j, to_height(static_cast<f32>(d.height(i, j)) + step * w)); });
        break;
    }
    case TerrainBrushMode::Flatten: {
        const f32 target = b.flatten_height * units + static_cast<f32>(kTerrainZeroHeight);
        for_each([&](u32 i, u32 j, f32 w) {
            const f32 k = 1.0f - std::exp(-strength * 14.0f * seconds * w);
            const f32 h = static_cast<f32>(d.height(i, j));
            d.set_height(i, j, to_height(glm::mix(h, target, k)));
        });
        break;
    }
    case TerrainBrushMode::Smooth: {
        // Box average over a neighbourhood that grows with the brush, read from a copy.
        const i32 reach = std::clamp(static_cast<i32>(b.radius / cell / 6.0f), 1, 8);
        const i32 ax = std::max(0, r.x0 - reach), az = std::max(0, r.z0 - reach);
        const i32 bx = std::min(last, r.x1 + reach), bz = std::min(last, r.z1 + reach);
        const i32 wdt = bx - ax + 1, hgt = bz - az + 1;
        // Summed-area table (one extra row and column of zeros).
        std::vector<f64> sum(static_cast<usize>(wdt + 1) * static_cast<usize>(hgt + 1), 0.0);
        auto at = [&](i32 i, i32 j) -> f64& { return sum[static_cast<usize>(j) * static_cast<usize>(wdt + 1) + static_cast<usize>(i)]; };
        for (i32 j = 0; j < hgt; ++j) {
            f64 row = 0.0;
            for (i32 i = 0; i < wdt; ++i) {
                row += d.height(static_cast<u32>(ax + i), static_cast<u32>(az + j));
                at(i + 1, j + 1) = at(i + 1, j) + row;
            }
        }
        for_each([&](u32 i, u32 j, f32 w) {
            const i32 i0 = std::max(static_cast<i32>(i) - reach, ax) - ax, i1 = std::min(static_cast<i32>(i) + reach, bx) - ax + 1;
            const i32 j0 = std::max(static_cast<i32>(j) - reach, az) - az, j1 = std::min(static_cast<i32>(j) + reach, bz) - az + 1;
            const f64 avg = (at(i1, j1) - at(i0, j1) - at(i1, j0) + at(i0, j0)) / static_cast<f64>((i1 - i0) * (j1 - j0));
            const f32 k = 1.0f - std::exp(-strength * 24.0f * seconds * w);
            d.set_height(i, j, to_height(glm::mix(static_cast<f32>(d.height(i, j)), static_cast<f32>(avg), k)));
        });
        break;
    }
    case TerrainBrushMode::Hills: {
        const f32 sign = b.invert ? -1.0f : 1.0f;
        const f32 step = sign * strength * 14.0f * seconds * units;
        const f32 freq = 1.0f / std::max(b.radius * 0.6f, cell * 4.0f);
        for_each([&](u32 i, u32 j, f32 w) {
            const f32 n = terrain_fbm((static_cast<f32>(i) * cell) * freq, (static_cast<f32>(j) * cell) * freq, 7u, 3);
            d.set_height(i, j, to_height(static_cast<f32>(d.height(i, j)) + step * w * (0.35f + n)));
        });
        break;
    }
    case TerrainBrushMode::Paint: {
        const u32 layer = std::min(b.layer, kTerrainLayers - 1);
        for_each([&](u32 i, u32 j, f32 w) {
            const i32 amount = static_cast<i32>(std::ceil(strength * 8.0f * seconds * w * 255.0f));
            auto      sw     = d.weights(i, j);
            if (!b.invert) {
                add_weight(sw, layer, amount);
            } else if (sw[layer] > 0) { // erase: give the layer's share back to the ground layer
                const u32 base = layer == 0 ? 2u : 0u;
                const i32 take = std::min(amount, static_cast<i32>(sw[layer]));
                sw[layer]      = static_cast<u8>(sw[layer] - take);
                sw[base]       = static_cast<u8>(sw[base] + take);
            }
            d.set_weights(i, j, sw);
        });
        break;
    }
    }
    d.mark_dirty(r, b.mode != TerrainBrushMode::Paint);
    return r;
}

usize TerrainEdit::bytes() const {
    usize total = 0;
    for (const Tile& t : tiles) {
        total += (t.heights_before.size() + t.heights_after.size()) * 2 + t.weights_before.size() +
                 t.weights_after.size();
    }
    return total;
}

namespace {
// The samples owned by tile (tx, tz): [t * 32, t * 32 + 31], the last tile also owns the far edge.
TerrainRect tile_rect(const TerrainData& d, u32 tx, u32 tz) {
    const i32 tile = static_cast<i32>(kTerrainTile), last = static_cast<i32>(d.samples()) - 1;
    TerrainRect r;
    r.x0 = static_cast<i32>(tx) * tile;
    r.z0 = static_cast<i32>(tz) * tile;
    r.x1 = tx + 1 == d.tiles() ? last : r.x0 + tile - 1;
    r.z1 = tz + 1 == d.tiles() ? last : r.z0 + tile - 1;
    return r;
}
void read_tile(const TerrainData& d, const TerrainRect& r, std::vector<u16>& heights, std::vector<u8>& weights) {
    heights.clear();
    weights.clear();
    for (i32 z = r.z0; z <= r.z1; ++z) {
        for (i32 x = r.x0; x <= r.x1; ++x) {
            heights.push_back(d.height(static_cast<u32>(x), static_cast<u32>(z)));
            const auto w = d.weights(static_cast<u32>(x), static_cast<u32>(z));
            weights.insert(weights.end(), w.begin(), w.end());
        }
    }
}
} // namespace

void apply_terrain_edit(TerrainData& d, const TerrainEdit& edit, bool redo) {
    for (const TerrainEdit::Tile& t : edit.tiles) {
        if (t.x >= d.tiles() || t.z >= d.tiles()) {
            continue;
        }
        const TerrainRect       r       = tile_rect(d, t.x, t.z);
        const std::vector<u16>& heights = redo ? t.heights_after : t.heights_before;
        const std::vector<u8>&  weights = redo ? t.weights_after : t.weights_before;
        const usize count = static_cast<usize>(r.x1 - r.x0 + 1) * static_cast<usize>(r.z1 - r.z0 + 1);
        if (heights.size() != count || weights.size() != count * kTerrainLayers) {
            continue; // recorded at another resolution
        }
        usize i = 0;
        for (i32 z = r.z0; z <= r.z1; ++z) {
            for (i32 x = r.x0; x <= r.x1; ++x, ++i) {
                d.set_height(static_cast<u32>(x), static_cast<u32>(z), heights[i]);
                std::array<u8, kTerrainLayers> w{};
                std::copy_n(weights.begin() + static_cast<std::ptrdiff_t>(i * kTerrainLayers), kTerrainLayers, w.begin());
                d.set_weights(static_cast<u32>(x), static_cast<u32>(z), w);
            }
        }
        if (t.heights_before != t.heights_after) {
            d.mark_dirty(r, true);
        }
        if (t.weights_before != t.weights_after) {
            d.mark_dirty(r, false);
        }
    }
    d.commit();
}

TerrainStroke::TerrainStroke(std::shared_ptr<TerrainData> data) : data_(std::move(data)) {
    data_->stroke_active = true;
}

TerrainStroke::~TerrainStroke() {
    if (!done_) {
        (void)finish();
    }
}

void TerrainStroke::remember(const TerrainRect& rect) {
    if (rect.empty()) {
        return;
    }
    const i32 last = static_cast<i32>(data_->tiles()) - 1;
    auto      tile = [last](i32 s) { return static_cast<u32>(std::clamp(s / static_cast<i32>(kTerrainTile), 0, last)); };
    for (u32 tz = tile(rect.z0); tz <= tile(rect.z1); ++tz) {
        for (u32 tx = tile(rect.x0); tx <= tile(rect.x1); ++tx) {
            if (before_.contains({ tx, tz })) {
                continue;
            }
            TerrainEdit::Tile& t = before_[{ tx, tz }];
            t.x                  = tx;
            t.z                  = tz;
            read_tile(*data_, tile_rect(*data_, tx, tz), t.heights_before, t.weights_before);
        }
    }
}

void TerrainStroke::apply(const TerrainShapeParams& p, const TerrainBrush& brush, f32 x, f32 z, f32 seconds) {
    if (done_ || !std::isfinite(x) || !std::isfinite(z)) {
        return;
    }
    const f32   cell = terrain_cell_size(*data_, p);
    const f32   half = p.size * 0.5f;
    const i32   last = static_cast<i32>(data_->samples()) - 1;
    auto        s    = [&](f32 v) { return std::clamp(static_cast<i32>(std::floor((v + half) / cell)), 0, last); };
    TerrainRect r{ s(x - brush.radius), s(z - brush.radius), s(x + brush.radius + cell), s(z + brush.radius + cell) };
    remember(r);
    (void)apply_terrain_brush(*data_, p, brush, x, z, seconds);
}

TerrainEdit TerrainStroke::finish() {
    TerrainEdit edit;
    if (done_) {
        return edit;
    }
    done_                = true;
    data_->stroke_active = false;
    for (auto& [key, t] : before_) {
        const TerrainRect r = tile_rect(*data_, t.x, t.z);
        read_tile(*data_, r, t.heights_after, t.weights_after);
        if (t.heights_after == t.heights_before && t.weights_after == t.weights_before) {
            continue;
        }
        data_->mark_dirty(r, false); // re-bake the textures at full resolution
        edit.tiles.push_back(std::move(t));
    }
    before_.clear();
    data_->commit();
    return edit;
}

void generate_terrain_hills(TerrainData& d, const TerrainShapeParams& p, u32 seed, f32 height, f32 spacing) {
    const f32 cell  = terrain_cell_size(d, p);
    const f32 freq  = 1.0f / std::max(spacing, cell * 4.0f);
    const f32 units = 65535.0f / p.max_height;
    for (u32 j = 0; j < d.samples(); ++j) {
        for (u32 i = 0; i < d.samples(); ++i) {
            const f32 x = static_cast<f32>(i) * cell * freq, z = static_cast<f32>(j) * cell * freq;
            const f32 n = std::clamp(terrain_fbm(x, z, seed, 5) * 1.4f + 0.25f, -0.25f, 1.0f);
            d.set_height(i, j, to_height(static_cast<f32>(kTerrainZeroHeight) + n * height * units));
        }
    }
    d.mark_all_dirty();
}

std::shared_ptr<TerrainData> resample_terrain(const TerrainData& d, u32 samples) {
    auto        out   = std::make_shared<TerrainData>(samples);
    const f32   scale = static_cast<f32>(d.samples() - 1) / static_cast<f32>(out->samples() - 1);
    for (u32 j = 0; j < out->samples(); ++j) {
        for (u32 i = 0; i < out->samples(); ++i) {
            const f32 u = static_cast<f32>(i) * scale, v = static_cast<f32>(j) * scale;
            const u32 x = std::min(static_cast<u32>(u), d.samples() - 2);
            const u32 z = std::min(static_cast<u32>(v), d.samples() - 2);
            const f32 fx = u - static_cast<f32>(x), fz = v - static_cast<f32>(z);
            auto      lerp4 = [&](f32 a, f32 b, f32 c, f32 e) {
                return glm::mix(glm::mix(a, b, fx), glm::mix(c, e, fx), fz);
            };
            out->set_height(i, j,
                            to_height(lerp4(d.height(x, z), d.height(x + 1, z), d.height(x, z + 1), d.height(x + 1, z + 1))));
            const auto w00 = d.weights(x, z), w10 = d.weights(x + 1, z), w01 = d.weights(x, z + 1),
                       w11 = d.weights(x + 1, z + 1);
            std::array<u8, kTerrainLayers> w{};
            i32                            total = 0;
            for (u32 l = 1; l < kTerrainLayers; ++l) {
                w[l] = static_cast<u8>(lerp4(w00[l], w10[l], w01[l], w11[l]));
                total += w[l];
            }
            w[0] = static_cast<u8>(std::max(0, 255 - total));
            out->set_weights(i, j, w);
        }
    }
    out->images() = d.images();
    out->set_unsaved(true);
    return out;
}

} // namespace aether::gameplay
