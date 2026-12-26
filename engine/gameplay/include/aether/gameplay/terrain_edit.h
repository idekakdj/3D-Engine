// aether/gameplay/terrain_edit.h — sculpting and painting: brushes, strokes with region-sized
// undo records, the hills generator and resampling. GPU-free. Main thread only.
#pragma once

#include "aether/gameplay/terrain.h"

namespace aether::gameplay {

enum class TerrainBrushMode : u8 { Raise = 0, Lower, Smooth, Flatten, Hills, Paint };

struct TerrainBrush {
    TerrainBrushMode mode = TerrainBrushMode::Raise;
    f32  radius = 12.0f;        // metres
    f32  strength = 0.5f;       // 0..1
    f32  falloff = 0.6f;        // 0 = hard edge, 1 = fades from the centre
    u32  layer = 1;             // Paint
    f32  flatten_height = 0.0f; // Flatten: target, metres relative to the entity
    bool invert = false;        // Shift: raise <-> lower, hills <-> hollows, paint -> erase
};

// Influence at `distance` from the centre (1 at the centre, 0 at and beyond the radius).
[[nodiscard]] f32 terrain_brush_weight(f32 distance, f32 radius, f32 falloff);

// Applies `seconds` of brushing centred on (x, z) (terrain-local). Returns the touched samples.
TerrainRect apply_terrain_brush(TerrainData& d, const TerrainShapeParams& p, const TerrainBrush& brush, f32 x, f32 z,
                                f32 seconds);

// The changed region of one stroke: whole 32x32 tiles, before and after.
struct TerrainEdit {
    struct Tile {
        u32              x = 0, z = 0; // tile coordinates
        std::vector<u16> heights_before, heights_after;
        std::vector<u8>  weights_before, weights_after;
    };
    std::vector<Tile> tiles;
    [[nodiscard]] bool  empty() const { return tiles.empty(); }
    [[nodiscard]] usize bytes() const;
};

// Writes the edit's "after" (redo) or "before" (undo) samples back and commits.
void apply_terrain_edit(TerrainData& d, const TerrainEdit& edit, bool redo);

class TerrainStroke {
public:
    explicit TerrainStroke(std::shared_ptr<TerrainData> data);
    ~TerrainStroke(); // finishes an unfinished stroke (the changes stay)
    TerrainStroke(const TerrainStroke&)            = delete;
    TerrainStroke& operator=(const TerrainStroke&) = delete;

    void apply(const TerrainShapeParams& p, const TerrainBrush& brush, f32 x, f32 z, f32 seconds);
    // Saves the tiles of `rect` before they are modified by the caller.
    void remember(const TerrainRect& rect);
    // Ends the stroke: physics is committed; returns only the tiles that really changed.
    [[nodiscard]] TerrainEdit finish();
    [[nodiscard]] const std::shared_ptr<TerrainData>& data() const { return data_; }

private:
    std::shared_ptr<TerrainData>                  data_;
    std::map<std::pair<u32, u32>, TerrainEdit::Tile> before_;
    bool                                          done_ = false;
};

// Replaces all heights by rolling hills (amplitude `height` metres, hill spacing `spacing`).
void generate_terrain_hills(TerrainData& d, const TerrainShapeParams& p, u32 seed, f32 height, f32 spacing);
// A copy with another resolution (bilinear).
[[nodiscard]] std::shared_ptr<TerrainData> resample_terrain(const TerrainData& d, u32 samples);

// Smooth value noise in [-1, 1] and its fractal sum, used by the brush, generator and textures.
[[nodiscard]] f32 terrain_noise(f32 x, f32 z, u32 seed);
[[nodiscard]] f32 terrain_fbm(f32 x, f32 z, u32 seed, u32 octaves);

} // namespace aether::gameplay
