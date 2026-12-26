// aether/gameplay/terrain_scene.h — terrain in a World: the scene codec, physics height fields,
// height / ray queries over every terrain and the subsystem that keeps physics up to date.
// Main thread only.
#pragma once

#include "aether/core/subsystem.h"
#include "aether/gameplay/terrain.h"
#include "aether/scene/entity.h"

#include <memory>
#include <optional>

namespace aether {
class World;
}

namespace aether::gameplay {

// Scene-serializer codec "Terrain" (called by register_gameplay_codecs).
bool register_terrain_codec(World& world);

// Adds / refreshes / removes the physics height field of every TerrainComponent entity. Cheap when
// nothing changed; follows the data's committed revision.
void sync_terrain_physics(World& world);

struct TerrainInstance {
    Entity                       entity = kNullEntity;
    std::shared_ptr<TerrainData> data;
    TerrainShapeParams           params{};
    Vec3                         origin{ 0.0f }; // the entity's world position
    [[nodiscard]] f32 height_at(f32 world_x, f32 world_z) const;
};
[[nodiscard]] std::optional<TerrainInstance> terrain_of(const World& world, Entity e);
// The terrain covering (x, z); the highest one when several do.
[[nodiscard]] std::optional<TerrainInstance> find_terrain_at(const World& world, f32 x, f32 z);

struct TerrainHit {
    Entity entity = kNullEntity;
    Vec3   point{ 0.0f };
    f32    distance = 0.0f;
};
[[nodiscard]] std::optional<TerrainHit> raycast_terrains(const World& world, const Vec3& origin, const Vec3& direction,
                                                         f32 max_distance = 1.0e5f);

class TerrainSubsystem final : public ISubsystem {
public:
    [[nodiscard]] const char* name() const override { return "Terrain"; }
    void on_fixed_update(FixedContext& ctx) override;
    void on_update(FrameContext& ctx) override;
};

} // namespace aether::gameplay
