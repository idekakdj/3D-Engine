// aether/gameplay/terrain_mesh.h — GPU-free terrain rendering pieces: the chunk layout, chunk
// meshes with all LOD levels (one submesh each) and edge skirts, distance LOD selection with
// hysteresis, and the CPU bake of a chunk's albedo / roughness textures from the layer weights.
#pragma once

#include "aether/gameplay/terrain.h"

namespace aether::gameplay {

struct TerrainLayout {
    u32 quads = 32;        // LOD 0 quads per chunk edge
    u32 chunks = 8;        // per terrain edge
    u32 lods = 4;          // strides 1, 2, 4 ... (the coarsest keeps 4 quads per edge)
    u32 texture_size = 256; // albedo texels per chunk edge, gutter included
    u32 gutter = 8;        // texels repeated from the neighbours (keeps mips seamless)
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

struct TerrainChunkTextures {
    u32             size = 0;           // albedo: size^2 RGBA8 sRGB
    std::vector<u8> albedo;
    u32             rough_size = 0;     // metallic-roughness: G = roughness
    std::vector<u8> roughness;
};
// `texture_size` / `gutter` as in the layout (or halved while a stroke runs).
[[nodiscard]] TerrainChunkTextures bake_terrain_chunk(const TerrainData& d, const TerrainComponent& c,
                                                      const TerrainLayout& l, u32 cx, u32 cz, u32 texture_size,
                                                      u32 gutter);

} // namespace aether::gameplay
