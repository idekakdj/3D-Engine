// lod.h — level-of-detail selection math (pure; mirrored by shaders/renderer/lod.glsl).
//
// Private header. A view picks the coarsest level whose simplification error, scaled by the
// instance and projected into that view, is at most the threshold in pixels. Thread-safe.
#pragma once

#include "aether/core/geometry.h"
#include "aether/core/math.h"
#include "aether/core/types.h"

#include <algorithm>
#include <cmath>

namespace aether::renderer {

// Coarser coarsening needs this much headroom (hysteresis, main view only).
inline constexpr f32 kLodHysteresis = 0.8f;
// Threshold multipliers of the secondary views (shadow texels / capture texels).
inline constexpr f32 kLodShadowScale = 2.0f;
inline constexpr f32 kLodReflectionScale = 2.0f;
inline constexpr f32 kLodGiScale = 4.0f;

// One mesh's LOD chain for one submesh. index / meshlet deltas are relative to LOD 0.
// Matches GpuLodTable in shaders/renderer/cull_data.glsl (scalar layout).
struct LodTable {
    u32 count = 1; // levels, including LOD 0
    f32 error[kMaxMeshLods]{};
    u32 index_delta[kMaxMeshLods]{};
    u32 index_count[kMaxMeshLods]{};
    u32 meshlet_delta[kMaxMeshLods]{};
    u32 meshlet_count[kMaxMeshLods]{};
};
static_assert(sizeof(LodTable) == 4 + 20 * kMaxMeshLods);

struct LodView {
    Vec3 eye{ 0.0f };
    // Projected pixels of one world unit at distance 1 (perspective) or anywhere (ortho),
    // divided by the threshold. 0 = always LOD 0.
    f32  k = 0.0f;
    f32  near_z = 0.1f;
    bool ortho = false;
};

[[nodiscard]] inline LodView make_lod_view(const Vec3& eye, f32 pixels_per_unit, f32 threshold_px, f32 near_z,
                                           bool ortho) {
    LodView v;
    v.eye = eye;
    v.k = threshold_px > 0.0f ? pixels_per_unit / threshold_px : 0.0f;
    v.near_z = near_z;
    v.ortho = ortho;
    return v;
}

// Largest axis scale of the instance transform (object-space error -> world).
[[nodiscard]] inline f32 lod_scale(const Mat4& m) {
    const Vec3 x(m[0]), y(m[1]), z(m[2]);
    return std::sqrt(std::max({ glm::dot(x, x), glm::dot(y, y), glm::dot(z, z) }));
}

// Distance the projection divides by: eye to the nearest point of the world bounds.
[[nodiscard]] inline f32 lod_distance(const LodView& view, const AABB& bounds) {
    if (view.ortho) {
        return 1.0f;
    }
    const Vec3 d = glm::max(glm::max(bounds.min - view.eye, view.eye - bounds.max), Vec3(0.0f));
    return std::max(std::sqrt(glm::dot(d, d)), view.near_z);
}

// `previous` is last frame's level (-1 = none): switching to a coarser one than that needs
// its error below kLodHysteresis times the threshold; refining is immediate.
[[nodiscard]] inline u32 select_lod(const LodTable& t, f32 scale, f32 distance, f32 k, i32 previous = -1) {
    if (!(k > 0.0f)) {
        return 0;
    }
    const f32 per_unit = scale * k;
    u32       level = 0, strict = 0;
    for (u32 i = 1; i < t.count; ++i) {
        const f32 e = t.error[i] * per_unit;
        if (e <= distance) {
            level = i;
        }
        if (e <= distance * kLodHysteresis) {
            strict = i;
        }
    }
    if (previous >= 0 && level > static_cast<u32>(previous)) {
        level = std::max(static_cast<u32>(previous), strict);
    }
    return level;
}

} // namespace aether::renderer
