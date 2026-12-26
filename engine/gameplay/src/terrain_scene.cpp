// terrain_scene.cpp — see terrain_scene.h.
#include "aether/gameplay/terrain_scene.h"

#include "aether/gameplay/application.h"
#include "aether/physics/components.h"
#include "aether/scene/components.h"
#include "aether/scene/scene_serializer.h"
#include "aether/scene/visibility.h"
#include "aether/scene/world.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <vector>

namespace aether::gameplay {

namespace {

using nlohmann::json;

json rgb(const Vec3& v) { return json::array({ v.x, v.y, v.z }); }

bool read(const json& j, const char* key, f32& out) {
    const auto it = j.find(key);
    if (it == j.end()) {
        return true;
    }
    if (!it->is_number()) {
        return false;
    }
    out = it->get<f32>();
    return true;
}
bool read(const json& j, const char* key, bool& out) {
    const auto it = j.find(key);
    if (it == j.end()) {
        return true;
    }
    if (!it->is_boolean()) {
        return false;
    }
    out = it->get<bool>();
    return true;
}

bool load_layers(const json& j, TerrainComponent& c) {
    const auto it = j.find("layers");
    if (it == j.end()) {
        return true;
    }
    if (!it->is_array() || it->size() > kTerrainLayers) {
        return false;
    }
    for (usize i = 0; i < it->size(); ++i) {
        const json& l = (*it)[i];
        if (!l.is_object()) {
            return false;
        }
        TerrainLayer& out = c.layers[i];
        if (const auto col = l.find("color"); col != l.end()) {
            if (!col->is_array() || col->size() != 3 || !(*col)[0].is_number() || !(*col)[1].is_number() ||
                !(*col)[2].is_number()) {
                return false;
            }
            out.color = Vec3((*col)[0].get<f32>(), (*col)[1].get<f32>(), (*col)[2].get<f32>());
        }
        if (!read(l, "tiling", out.tiling) || !read(l, "roughness", out.roughness)) {
            return false;
        }
    }
    return true;
}

// What the physics height field was built from.
struct TerrainPhysicsState {
    const TerrainData* data = nullptr;
    u64                revision = 0;
    f32                size = 0.0f;
    f32                max_height = 0.0f;
};

} // namespace

bool register_terrain_codec(World& world) {
    scene::ComponentCodec codec;
    codec.name = "Terrain";
    codec.save = [](const World& w, Entity e, std::string& out) {
        const auto* c = w.try_get<TerrainComponent>(e);
        if (c == nullptr) {
            return false;
        }
        json layers = json::array();
        for (const TerrainLayer& l : c->layers) {
            layers.push_back(json{ { "color", rgb(l.color) }, { "tiling", l.tiling }, { "roughness", l.roughness } });
        }
        out = json{ { "data", c->data },           { "size", c->size },
                    { "resolution", c->resolution }, { "max_height", c->max_height },
                    { "layers", layers },          { "auto_rock", c->auto_rock },
                    { "rock_angle", c->rock_angle_deg }, { "cast_shadows", c->cast_shadows } }
                  .dump();
        return true;
    };
    codec.load = [](World& w, Entity e, StringView text) -> Result<void> {
        const json j = json::parse(text.begin(), text.end(), nullptr, false);
        TerrainComponent c;
        bool ok = j.is_object();
        if (ok) {
            if (const auto it = j.find("data"); it != j.end()) {
                ok = it->is_string();
                if (ok) {
                    c.data = it->get<std::string>();
                }
            }
            if (const auto it = j.find("resolution"); ok && it != j.end()) {
                ok = it->is_number_unsigned();
                if (ok) {
                    c.resolution = TerrainData::clamp_resolution(static_cast<u32>(std::min<u64>(it->get<u64>(), kTerrainMaxSamples)));
                }
            }
            ok = ok && read(j, "size", c.size) && read(j, "max_height", c.max_height) && read(j, "auto_rock", c.auto_rock) &&
                 read(j, "rock_angle", c.rock_angle_deg) && read(j, "cast_shadows", c.cast_shadows) && load_layers(j, c);
        }
        if (!ok) {
            return Error{ ErrorCode::InvalidArgument, "malformed Terrain component" };
        }
        w.add<TerrainComponent>(e, std::move(c));
        return {};
    };
    return scene::register_component_codec(world, std::move(codec));
}

void sync_terrain_physics(World& world) {
    auto& reg = world.registry();
    std::vector<Entity> gone;
    for (const Entity e : reg.view<const TerrainPhysicsState>()) {
        if (!reg.all_of<TerrainComponent>(e)) {
            gone.push_back(e);
        }
    }
    for (const Entity e : gone) {
        reg.remove<TerrainPhysicsState>(e);
        reg.remove<physics::HeightFieldColliderComponent>(e);
    }
    for (const auto [e, component] : reg.view<const TerrainComponent>().each()) {
        const std::shared_ptr<TerrainData> data = terrain_library().get(component.data);
        if (!data) {
            if (reg.all_of<TerrainPhysicsState>(e)) {
                reg.remove<TerrainPhysicsState>(e);
                reg.remove<physics::HeightFieldColliderComponent>(e);
            }
            continue;
        }
        const TerrainShapeParams p = shape_params(component);
        const TerrainPhysicsState now{ data.get(), data->committed_revision(), p.size, p.max_height };
        if (const auto* s = reg.try_get<TerrainPhysicsState>(e);
            s != nullptr && s->data == now.data && s->revision == now.revision && s->size == now.size &&
            s->max_height == now.max_height && reg.all_of<physics::HeightFieldColliderComponent>(e)) {
            continue;
        }
        auto heights = std::make_shared<std::vector<f32>>();
        heights->reserve(data->heights().size());
        for (const u16 h : data->heights()) {
            heights->push_back(terrain_height_value(h, p.max_height));
        }
        physics::HeightFieldColliderComponent field;
        field.heights = std::move(heights);
        field.samples = data->samples();
        field.cell    = terrain_cell_size(*data, p);
        field.offset  = Vec3(-p.size * 0.5f, 0.0f, -p.size * 0.5f);
        reg.emplace_or_replace<physics::HeightFieldColliderComponent>(e, std::move(field));
        reg.emplace_or_replace<TerrainPhysicsState>(e, now);
    }
}

f32 TerrainInstance::height_at(f32 world_x, f32 world_z) const {
    return origin.y + terrain_height_at(*data, params, world_x - origin.x, world_z - origin.z);
}

std::optional<TerrainInstance> terrain_of(const World& world, Entity e) {
    if (!world.valid(e)) {
        return std::nullopt;
    }
    const auto* c = world.try_get<TerrainComponent>(e);
    if (c == nullptr) {
        return std::nullopt;
    }
    std::shared_ptr<TerrainData> data = terrain_library().get(c->data);
    if (!data) {
        return std::nullopt;
    }
    return TerrainInstance{ e, std::move(data), shape_params(*c), Vec3(world.world_matrix(e)[3]) };
}

std::optional<TerrainInstance> find_terrain_at(const World& world, f32 x, f32 z) {
    std::optional<TerrainInstance> best;
    f32                            best_height = 0.0f;
    for (const Entity e : world.registry().view<const TerrainComponent>()) {
        auto t = terrain_of(world, e);
        if (!t || !terrain_contains(t->params, x - t->origin.x, z - t->origin.z)) {
            continue;
        }
        const f32 h = t->height_at(x, z);
        if (!best || h > best_height) {
            best_height = h;
            best        = std::move(t);
        }
    }
    return best;
}

std::optional<TerrainHit> raycast_terrains(const World& world, const Vec3& origin, const Vec3& direction,
                                           f32 max_distance) {
    std::optional<TerrainHit> best;
    for (const Entity e : world.registry().view<const TerrainComponent>()) {
        const auto t = terrain_of(world, e);
        if (!t || !scene::is_visible_in_hierarchy(world, e)) {
            continue;
        }
        const auto d = terrain_raycast(*t->data, t->params, origin - t->origin, direction,
                                       best ? best->distance : max_distance);
        if (d) {
            best = TerrainHit{ e, origin + glm::normalize(direction) * *d, *d };
        }
    }
    return best;
}

void TerrainSubsystem::on_fixed_update(FixedContext& ctx) {
    if (ctx.engine != nullptr && ctx.engine->world != nullptr) {
        sync_terrain_physics(*ctx.engine->world);
    }
}

void TerrainSubsystem::on_update(FrameContext& ctx) {
    if (ctx.engine != nullptr && ctx.engine->world != nullptr) {
        sync_terrain_physics(*ctx.engine->world);
    }
}

} // namespace aether::gameplay
