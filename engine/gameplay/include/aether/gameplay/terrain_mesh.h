// aether/gameplay/terrain_mesh.h — GPU-free terrain rendering pieces: the chunk layout, chunk
// meshes with all LOD levels (one submesh each) and edge skirts, distance LOD selection with
// hysteresis, and the textures of the per-pixel layer blend (ADR-0023): a chunk's weight map, the
// tiling layer textures and the noise that breaks up borders and repetition.
#pragma once

#include "aether/gameplay/terrain.h"

#include <array>
#include <vector>

namespace aether::gameplay {

struct TerrainLayout {
    u32 quads = 32;        // LOD 0 quads per chunk edge
    u32 chunks = 8;        // per terrain edge
    u32 lods = 4;          // strides 1, 2, 4 ... (the coarsest keeps 4 quads per edge)
};
[[nodiscard]] TerrainLayout terrain_layout(u32 samples, f32 size);
[[nodiscard]] TerrainRect   terrain_chunk_rect(const TerrainLayout& l, u32 cx, u32 cz);

struct TerrainChunkMesh {
    std::vector<Vertex>  vertices; // grid (quads + 1)^2, then the skirt vertices
    std::vector<u32>     indices;
    std::vector<Submesh> lods;     // one per level, grid + skirt
    AABB                 bounds{};
    f32                  skirt_depth = 0.0f;
};
[[nodiscard]] TerrainChunkMesh build_terrain_chunk(const TerrainData& d, const TerrainShapeParams& p,
                                                   const TerrainLayout& l, u32 cx, u32 cz);

// Distance from `point` to the box (0 inside).
[[nodiscard]] f32 distance_to_aabb(const AABB& box, const Vec3& point);
// Level for a chunk `distance` metres away: level k starts at base * 2^(k-1). `current` < lods
// keeps its level until the distance leaves its band by 15 %.
[[nodiscard]] u32 select_terrain_lod(f32 distance, f32 base, u32 lods, u32 current);
[[nodiscard]] f32 terrain_lod_base(const TerrainLayout& l, f32 size);

// A chunk's weight map: (quads + 1)^2 RGBA8, one texel per height sample (R = layer 0 .. A = layer 3),
// with the automatic rock applied. The chunk mesh's uv0 runs 0..1 from the first sample to the last.
[[nodiscard]] std::vector<u8> bake_terrain_weights(const TerrainData& d, const TerrainComponent& c,
                                                   const TerrainLayout& l, u32 cx, u32 cz);

// The four layer textures as a tightly packed RGBA8 (sRGB) array of size^2 layers: a layer's image,
// or its built-in tiling grain stored at half brightness (so it may exceed 1 after scaling).
struct TerrainLayerArray {
    u32                               size = 0;
    std::vector<u8>                   pixels;
    std::array<f32, kTerrainLayers>   scale{}; // linear factor to apply to layer k, before its colour
    std::array<Vec3, kTerrainLayers>  mean{};  // linear average of layer k, scale applied
};
inline constexpr u32 kTerrainGrainSize = 512; // texels per repeat of a built-in layer
[[nodiscard]] TerrainLayerArray build_terrain_layers(const std::array<TerrainImage, kTerrainLayers>& images);

// Tiling value noise, four independent channels, 32 cells per repeat (RGBA8, 256^2).
inline constexpr u32 kTerrainNoiseSize = 256;
[[nodiscard]] std::vector<u8> build_terrain_noise();

} // namespace aether::gameplay
