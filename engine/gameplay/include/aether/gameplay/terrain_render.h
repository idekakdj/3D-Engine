// aether/gameplay/terrain_render.h — turns TerrainComponents into renderer meshes, textures,
// materials and per-frame instances (one per chunk, LOD picked by camera distance). Owned by
// RenderResourceCache; rebuilds only the chunks whose data or settings changed. Main thread only.
#pragma once

#include "aether/core/math.h"
#include "aether/core/types.h"
#include "aether/scene/entity.h"

#include <functional>
#include <memory>

namespace aether {
class World;
}
namespace aether::renderer {
class Renderer;
struct RenderScene;
} // namespace aether::renderer

namespace aether::gameplay {

struct TerrainRenderStats {
    u32 chunks = 0;          // instances emitted this frame
    u32 triangles = 0;       // of the selected LODs, before culling
    u32 meshes_built = 0;    // this frame
    u32 textures_built = 0;  // this frame
    u64 texture_bytes = 0;   // resident (mips included)
    u64 mesh_bytes = 0;
};

class TerrainRenderer {
public:
    explicit TerrainRenderer(renderer::Renderer& renderer);
    ~TerrainRenderer(); // releases everything
    TerrainRenderer(const TerrainRenderer&)            = delete;
    TerrainRenderer& operator=(const TerrainRenderer&) = delete;

    // Appends the instances of every visible terrain; `out.view` must be set.
    void extract(const World& world, const std::function<Mat4(Entity)>& world_matrix, renderer::RenderScene& out);
    void clear();
    [[nodiscard]] const TerrainRenderStats& stats() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace aether::gameplay
