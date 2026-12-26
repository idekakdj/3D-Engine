// aether/gameplay/terrain.h — heightmap terrain: the component, its data (16-bit heights + 4 layer
// weights per sample), the ".aeterrain" file format, height queries and the shared data library.
//
// Coordinates: a terrain is a square of `size` metres centred on its entity (only the entity's
// translation is used; rotation and scale are ignored). Sample (i, j) sits at
// x = -size/2 + i * cell, z = -size/2 + j * cell. A stored height h means
// y = (h - kTerrainZeroHeight) / 65535 * max_height relative to the entity, so there is room to dig
// (a quarter of max_height) and to build (three quarters). Every quad is split along the diagonal
// (i, j)-(i+1, j+1), which is how the render mesh, the physics shape and height_at() agree.
//
// Thread-affinity: main thread only (const queries on one TerrainData may run concurrently).
#pragma once

#include "aether/core/error.h"
#include "aether/core/geometry.h"
#include "aether/core/math.h"
#include "aether/core/types.h"

#include <array>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace aether::gameplay {

inline constexpr u32  kTerrainLayers      = 4;
inline constexpr u32  kTerrainTile        = 32; // samples per undo tile edge
inline constexpr u32  kTerrainDirtyTile   = 8;  // samples per change-tracking tile edge
inline constexpr u32  kTerrainMinSamples  = 33;
inline constexpr u32  kTerrainMaxSamples  = 1025;
inline constexpr u16  kTerrainZeroHeight  = 16384;
inline constexpr u32  kTerrainImageSize   = 128; // layer textures are stored in the data file
inline constexpr f32  kTerrainMaxSize     = 1024.0f;
inline constexpr char kTerrainExtension[] = ".aeterrain";

// One paintable ground layer. `color` is sRGB and tints the layer's texture (when it has one).
struct TerrainLayer {
    Vec3 color{ 0.5f };
    f32  tiling = 6.0f;    // metres covered by one repeat of the texture / grain
    f32  roughness = 0.9f;
};

// Layer 1 is the rock layer used by auto_rock.
struct TerrainComponent {
    std::string data;                 // ".aeterrain" path relative to content/
    f32         size = 256.0f;        // metres along X and Z
    u32         resolution = 257;     // samples per edge (2^k + 1), mirrors the data file
    f32         max_height = 64.0f;   // metres covered by the 16-bit height range
    std::array<TerrainLayer, kTerrainLayers> layers{ {
        { Vec3(0.30f, 0.45f, 0.17f), 7.0f, 0.95f },  // grass
        { Vec3(0.47f, 0.44f, 0.41f), 11.0f, 0.85f }, // rock
        { Vec3(0.47f, 0.35f, 0.23f), 5.0f, 0.95f },  // dirt
        { Vec3(0.78f, 0.71f, 0.52f), 4.0f, 0.90f },  // sand
    } };
    bool auto_rock = true;            // steep slopes show the rock layer
    f32  rock_angle_deg = 34.0f;
    bool cast_shadows = true;
};

// Square sample rectangle, inclusive. Empty when x1 < x0.
struct TerrainRect {
    i32 x0 = 0, z0 = 0, x1 = -1, z1 = -1;
    [[nodiscard]] bool empty() const { return x1 < x0 || z1 < z0; }
    void               include(const TerrainRect& r);
};

// A layer texture: kTerrainImageSize^2 RGB8, sRGB. Empty = the layer uses its built-in grain.
using TerrainImage = std::vector<u8>;

class TerrainData {
public:
    // A flat terrain covered by layer 0. `samples` is clamped to a supported 2^k + 1 value.
    explicit TerrainData(u32 samples = 257);

    [[nodiscard]] static u32 clamp_resolution(u32 samples);

    [[nodiscard]] u32 samples() const { return n_; }
    [[nodiscard]] u32 tiles() const { return (n_ - 2) / kTerrainTile + 1; } // per edge
    [[nodiscard]] u16 height(u32 x, u32 z) const { return heights_[index(x, z)]; }
    void              set_height(u32 x, u32 z, u16 h) { heights_[index(x, z)] = h; }
    [[nodiscard]] std::array<u8, kTerrainLayers> weights(u32 x, u32 z) const;
    void                                         set_weights(u32 x, u32 z, const std::array<u8, kTerrainLayers>& w);
    [[nodiscard]] std::span<const u16> heights() const { return heights_; }
    [[nodiscard]] std::array<TerrainImage, kTerrainLayers>&       images() { return images_; }
    [[nodiscard]] const std::array<TerrainImage, kTerrainLayers>& images() const { return images_; }

    // ---- change tracking -----------------------------------------------------------------------
    // Call after writing samples. `height_changed` false = only the paint changed.
    void mark_dirty(const TerrainRect& rect, bool height_changed);
    void mark_all_dirty();
    // Newest revision of the heights / of the paint inside the sample rectangle.
    [[nodiscard]] u64 height_revision(const TerrainRect& rect) const;
    [[nodiscard]] u64 paint_revision(const TerrainRect& rect) const;
    [[nodiscard]] u64 revision() const { return revision_; }
    // Physics follows the committed revision, which the editor advances at the end of a stroke.
    [[nodiscard]] u64 committed_revision() const { return committed_; }
    void              commit() { committed_ = revision_; }
    [[nodiscard]] bool unsaved() const { return unsaved_; }
    void               set_unsaved(bool v) { unsaved_ = v; }
    // True while a brush stroke is running (textures are then baked at half resolution).
    bool stroke_active = false;

    // ---- file format ---------------------------------------------------------------------------
    [[nodiscard]] std::vector<u8> serialize() const;
    // Rejects anything truncated, altered or out of range (never trusts a size from the file).
    [[nodiscard]] static Result<std::shared_ptr<TerrainData>> deserialize(std::span<const u8> bytes);
    [[nodiscard]] Result<void> save(const std::filesystem::path& file) const; // atomic replace
    [[nodiscard]] static Result<std::shared_ptr<TerrainData>> load(const std::filesystem::path& file);

private:
    [[nodiscard]] usize index(u32 x, u32 z) const { return static_cast<usize>(z) * n_ + x; }
    [[nodiscard]] u32   dirty_tiles() const { return (n_ - 1) / kTerrainDirtyTile + 1; } // per edge
    [[nodiscard]] u64   newest(const std::vector<u64>& revisions, const TerrainRect& rect) const;

    u32                                      n_ = 0;
    std::vector<u16>                         heights_;
    std::vector<u8>                          weights_; // n * n * 4, each sample sums to 255
    std::array<TerrainImage, kTerrainLayers> images_;
    std::vector<u64>                         height_rev_; // per tile
    std::vector<u64>                         paint_rev_;
    u64                                      revision_ = 1;
    u64                                      committed_ = 1;
    bool                                     unsaved_ = false;
};

// ---- queries (x, z are relative to the terrain centre, y to the entity) ---------------------------
struct TerrainShapeParams {
    f32 size = 256.0f;
    f32 max_height = 64.0f;
};
[[nodiscard]] TerrainShapeParams shape_params(const TerrainComponent& c); // clamped to sane values

[[nodiscard]] inline f32 terrain_height_value(u16 h, f32 max_height) {
    return static_cast<f32>(static_cast<i32>(h) - kTerrainZeroHeight) * (max_height / 65535.0f);
}
[[nodiscard]] f32 terrain_cell_size(const TerrainData& d, const TerrainShapeParams& p);
[[nodiscard]] bool terrain_contains(const TerrainShapeParams& p, f32 x, f32 z);
// Height of the rendered / physical surface; positions outside are clamped to the edge.
[[nodiscard]] f32 terrain_height_at(const TerrainData& d, const TerrainShapeParams& p, f32 x, f32 z);
// Smooth normal (central differences at the samples, bilinear in between).
[[nodiscard]] Vec3 terrain_sample_normal(const TerrainData& d, const TerrainShapeParams& p, u32 x, u32 z);
[[nodiscard]] Vec3 terrain_normal_at(const TerrainData& d, const TerrainShapeParams& p, f32 x, f32 z);
// First hit of the ray (terrain-local space) with the surface within max_distance.
[[nodiscard]] std::optional<f32> terrain_raycast(const TerrainData& d, const TerrainShapeParams& p, const Vec3& origin,
                                                 const Vec3& direction, f32 max_distance = 1.0e5f);

// ---- shared data -----------------------------------------------------------------------------------
// One in-memory TerrainData per data file, shared by rendering, physics, scripts and the editor.
class TerrainLibrary {
public:
    void set_content_root(const std::filesystem::path& root);
    [[nodiscard]] const std::filesystem::path& content_root() const { return root_; }
    // Loads on first use. nullptr (logged once) for a missing, damaged or out-of-content file.
    [[nodiscard]] std::shared_ptr<TerrainData> get(const std::string& relative);
    void put(const std::string& relative, std::shared_ptr<TerrainData> data);
    [[nodiscard]] std::filesystem::path file_of(const std::string& relative) const; // empty if invalid
    [[nodiscard]] bool has_unsaved() const;
    Result<void>       save_unsaved();
    void               discard_unsaved(); // the next get() reloads from disk
    void               clear();

private:
    std::filesystem::path                               root_;
    std::map<std::string, std::shared_ptr<TerrainData>> entries_; // null = failed to load
};

[[nodiscard]] TerrainLibrary& terrain_library(); // process-wide

} // namespace aether::gameplay
