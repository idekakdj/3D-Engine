// terrain.cpp — terrain data, the .aeterrain format, height queries and the data library.
#include "aether/gameplay/terrain.h"

#include "aether/core/log.h"
#include "aether/core/paths.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <fstream>
#include <system_error>

namespace aether::gameplay {

namespace {

// Header: magic, version, samples, image flags, checksum of the payload, reserved.
constexpr u32   kMagic      = 0x52544541u; // "AETR"
constexpr u32   kVersion    = 1;
constexpr usize kHeaderSize = 24;
constexpr usize kImageBytes = static_cast<usize>(kTerrainImageSize) * kTerrainImageSize * 3;

void put_u32(std::vector<u8>& out, u32 v) {
    for (int i = 0; i < 4; ++i) {
        out.push_back(static_cast<u8>(v >> (8 * i)));
    }
}
u32 get_u32(std::span<const u8> in, usize at) {
    u32 v = 0;
    for (int i = 0; i < 4; ++i) {
        v |= static_cast<u32>(in[at + static_cast<usize>(i)]) << (8 * i);
    }
    return v;
}
u32 fnv1a(std::span<const u8> bytes) {
    u32 h = 2166136261u;
    for (const u8 b : bytes) {
        h = (h ^ b) * 16777619u;
    }
    return h;
}
bool supported_resolution(u32 n) {
    return n >= kTerrainMinSamples && n <= kTerrainMaxSamples && ((n - 1) & (n - 2)) == 0;
}

Error bad(const char* what) { return Error{ ErrorCode::InvalidArgument, std::format("terrain data: {}", what) }; }

} // namespace

void TerrainRect::include(const TerrainRect& r) {
    if (r.empty()) {
        return;
    }
    if (empty()) {
        *this = r;
        return;
    }
    x0 = std::min(x0, r.x0);
    z0 = std::min(z0, r.z0);
    x1 = std::max(x1, r.x1);
    z1 = std::max(z1, r.z1);
}

u32 TerrainData::clamp_resolution(u32 samples) {
    u32 n = kTerrainMinSamples;
    while (n < kTerrainMaxSamples && n < samples) {
        n = (n - 1) * 2 + 1;
    }
    return n;
}

TerrainData::TerrainData(u32 samples) : n_(clamp_resolution(samples)) {
    const usize count = static_cast<usize>(n_) * n_;
    heights_.assign(count, kTerrainZeroHeight);
    weights_.assign(count * kTerrainLayers, 0);
    for (usize i = 0; i < count; ++i) {
        weights_[i * kTerrainLayers] = 255;
    }
    height_rev_.assign(static_cast<usize>(dirty_tiles()) * dirty_tiles(), 1);
    paint_rev_ = height_rev_;
}

std::array<u8, kTerrainLayers> TerrainData::weights(u32 x, u32 z) const {
    std::array<u8, kTerrainLayers> w{};
    std::memcpy(w.data(), &weights_[index(x, z) * kTerrainLayers], kTerrainLayers);
    return w;
}

void TerrainData::set_weights(u32 x, u32 z, const std::array<u8, kTerrainLayers>& w) {
    std::memcpy(&weights_[index(x, z) * kTerrainLayers], w.data(), kTerrainLayers);
}

void TerrainData::mark_dirty(const TerrainRect& rect, bool height_changed) {
    if (rect.empty()) {
        return;
    }
    ++revision_;
    unsaved_       = true;
    const i32 last = static_cast<i32>(dirty_tiles()) - 1;
    auto      tile = [last](i32 s) { return std::clamp(s / static_cast<i32>(kTerrainDirtyTile), 0, last); };
    // One sample of margin: normals at a chunk border depend on the neighbour's samples.
    for (i32 tz = tile(rect.z0 - 1); tz <= tile(rect.z1 + 1); ++tz) {
        for (i32 tx = tile(rect.x0 - 1); tx <= tile(rect.x1 + 1); ++tx) {
            const usize t = static_cast<usize>(tz) * dirty_tiles() + static_cast<usize>(tx);
            (height_changed ? height_rev_ : paint_rev_)[t] = revision_;
        }
    }
}

void TerrainData::mark_all_dirty() {
    ++revision_;
    unsaved_ = true;
    std::fill(height_rev_.begin(), height_rev_.end(), revision_);
}

u64 TerrainData::newest(const std::vector<u64>& revisions, const TerrainRect& rect) const {
    u64       rev  = 0;
    const i32 last = static_cast<i32>(dirty_tiles()) - 1;
    auto      tile = [last](i32 s) { return std::clamp(s / static_cast<i32>(kTerrainDirtyTile), 0, last); };
    // The sample x1 is the neighbour's first: its tile is left out (mark_dirty's margin covers it).
    for (i32 tz = tile(rect.z0); tz <= tile(rect.z1 - 1); ++tz) {
        for (i32 tx = tile(rect.x0); tx <= tile(rect.x1 - 1); ++tx) {
            rev = std::max(rev, revisions[static_cast<usize>(tz) * dirty_tiles() + static_cast<usize>(tx)]);
        }
    }
    return rev;
}

u64 TerrainData::height_revision(const TerrainRect& rect) const { return newest(height_rev_, rect); }
u64 TerrainData::paint_revision(const TerrainRect& rect) const { return newest(paint_rev_, rect); }

std::vector<u8> TerrainData::serialize() const {
    std::vector<u8> payload;
    payload.reserve(heights_.size() * 2 + weights_.size() + kImageBytes * kTerrainLayers);
    for (const u16 h : heights_) {
        payload.push_back(static_cast<u8>(h));
        payload.push_back(static_cast<u8>(h >> 8));
    }
    payload.insert(payload.end(), weights_.begin(), weights_.end());
    u32 flags = 0;
    for (u32 l = 0; l < kTerrainLayers; ++l) {
        if (images_[l].size() == kImageBytes) {
            flags |= 1u << l;
            payload.insert(payload.end(), images_[l].begin(), images_[l].end());
        }
    }
    std::vector<u8> out;
    out.reserve(kHeaderSize + payload.size());
    put_u32(out, kMagic);
    put_u32(out, kVersion);
    put_u32(out, n_);
    put_u32(out, flags);
    put_u32(out, fnv1a(payload));
    put_u32(out, 0);
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

Result<std::shared_ptr<TerrainData>> TerrainData::deserialize(std::span<const u8> bytes) {
    if (bytes.size() < kHeaderSize || get_u32(bytes, 0) != kMagic) {
        return bad("not a terrain file");
    }
    if (get_u32(bytes, 4) != kVersion) {
        return bad("unsupported version");
    }
    const u32 n     = get_u32(bytes, 8);
    const u32 flags = get_u32(bytes, 12);
    if (!supported_resolution(n) || flags >= (1u << kTerrainLayers)) {
        return bad("invalid header");
    }
    const usize count    = static_cast<usize>(n) * n;
    usize       expected = count * 2 + count * kTerrainLayers;
    for (u32 l = 0; l < kTerrainLayers; ++l) {
        expected += (flags >> l & 1u) != 0 ? kImageBytes : 0;
    }
    const std::span<const u8> payload = bytes.subspan(kHeaderSize);
    if (payload.size() != expected) {
        return bad("wrong size (truncated?)");
    }
    if (fnv1a(payload) != get_u32(bytes, 16)) {
        return bad("checksum mismatch");
    }
    auto  d = std::make_shared<TerrainData>(n);
    usize at = 0;
    for (usize i = 0; i < count; ++i, at += 2) {
        d->heights_[i] = static_cast<u16>(payload[at] | (payload[at + 1] << 8));
    }
    std::memcpy(d->weights_.data(), payload.data() + at, d->weights_.size());
    at += d->weights_.size();
    for (u32 l = 0; l < kTerrainLayers; ++l) {
        if ((flags >> l & 1u) != 0) {
            d->images_[l].assign(payload.begin() + static_cast<std::ptrdiff_t>(at),
                                 payload.begin() + static_cast<std::ptrdiff_t>(at + kImageBytes));
            at += kImageBytes;
        }
    }
    return d;
}

Result<void> TerrainData::save(const std::filesystem::path& file) const {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::filesystem::path tmp = file;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        const std::vector<u8> bytes = serialize();
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        out.flush();
        if (!out) {
            return Error{ ErrorCode::IoError, std::format("cannot write {}", tmp.generic_string()) };
        }
    }
    std::filesystem::rename(tmp, file, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        return Error{ ErrorCode::IoError, std::format("cannot replace {}", file.generic_string()) };
    }
    return {};
}

Result<std::shared_ptr<TerrainData>> TerrainData::load(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in) {
        return Error{ ErrorCode::NotFound, std::format("terrain data not found: {}", file.generic_string()) };
    }
    const std::streamoff size = in.tellg();
    const usize largest = kHeaderSize + static_cast<usize>(kTerrainMaxSamples) * kTerrainMaxSamples * 6 +
                          kImageBytes * kTerrainLayers;
    if (size < 0 || static_cast<usize>(size) > largest) {
        return bad("implausible file size");
    }
    std::vector<u8> bytes(static_cast<usize>(size));
    in.seekg(0);
    in.read(reinterpret_cast<char*>(bytes.data()), size);
    if (!in) {
        return Error{ ErrorCode::IoError, std::format("cannot read {}", file.generic_string()) };
    }
    return deserialize(bytes);
}

// =================================================================================================
// queries
// =================================================================================================
TerrainShapeParams shape_params(const TerrainComponent& c) {
    TerrainShapeParams p;
    p.size       = std::isfinite(c.size) ? std::clamp(c.size, 1.0f, kTerrainMaxSize) : 256.0f;
    p.max_height = std::isfinite(c.max_height) ? std::clamp(c.max_height, 1.0f, 2000.0f) : 64.0f;
    return p;
}

f32 terrain_cell_size(const TerrainData& d, const TerrainShapeParams& p) {
    return p.size / static_cast<f32>(d.samples() - 1);
}

bool terrain_contains(const TerrainShapeParams& p, f32 x, f32 z) {
    return std::abs(x) <= p.size * 0.5f && std::abs(z) <= p.size * 0.5f;
}

namespace {
struct Cell {
    u32 x, z;
    f32 fx, fz;
};
Cell cell_at(const TerrainData& d, const TerrainShapeParams& p, f32 x, f32 z) {
    const f32  cell = terrain_cell_size(d, p);
    const f32  last = static_cast<f32>(d.samples() - 1);
    const f32  u    = std::clamp((x + p.size * 0.5f) / cell, 0.0f, last);
    const f32  v    = std::clamp((z + p.size * 0.5f) / cell, 0.0f, last);
    const u32  i    = std::min(static_cast<u32>(u), d.samples() - 2);
    const u32  j    = std::min(static_cast<u32>(v), d.samples() - 2);
    return Cell{ i, j, u - static_cast<f32>(i), v - static_cast<f32>(j) };
}
} // namespace

f32 terrain_height_at(const TerrainData& d, const TerrainShapeParams& p, f32 x, f32 z) {
    const Cell c   = cell_at(d, p, x, z);
    const f32  h00 = terrain_height_value(d.height(c.x, c.z), p.max_height);
    const f32  h11 = terrain_height_value(d.height(c.x + 1, c.z + 1), p.max_height);
    if (c.fz >= c.fx) {
        const f32 h01 = terrain_height_value(d.height(c.x, c.z + 1), p.max_height);
        return h00 + (h11 - h01) * c.fx + (h01 - h00) * c.fz;
    }
    const f32 h10 = terrain_height_value(d.height(c.x + 1, c.z), p.max_height);
    return h00 + (h10 - h00) * c.fx + (h11 - h10) * c.fz;
}

Vec3 terrain_sample_normal(const TerrainData& d, const TerrainShapeParams& p, u32 x, u32 z) {
    const u32 last = d.samples() - 1;
    const u32 xa = x > 0 ? x - 1 : 0, xb = std::min(x + 1, last);
    const u32 za = z > 0 ? z - 1 : 0, zb = std::min(z + 1, last);
    const f32 cell = terrain_cell_size(d, p);
    const f32 dx = (terrain_height_value(d.height(xb, z), p.max_height) -
                    terrain_height_value(d.height(xa, z), p.max_height)) /
                   (static_cast<f32>(xb - xa) * cell);
    const f32 dz = (terrain_height_value(d.height(x, zb), p.max_height) -
                    terrain_height_value(d.height(x, za), p.max_height)) /
                   (static_cast<f32>(zb - za) * cell);
    return glm::normalize(Vec3(-dx, 1.0f, -dz));
}

Vec3 terrain_normal_at(const TerrainData& d, const TerrainShapeParams& p, f32 x, f32 z) {
    const Cell c = cell_at(d, p, x, z);
    const Vec3 a = glm::mix(terrain_sample_normal(d, p, c.x, c.z), terrain_sample_normal(d, p, c.x + 1, c.z), c.fx);
    const Vec3 b = glm::mix(terrain_sample_normal(d, p, c.x, c.z + 1),
                            terrain_sample_normal(d, p, c.x + 1, c.z + 1), c.fx);
    return glm::normalize(glm::mix(a, b, c.fz));
}

std::optional<f32> terrain_raycast(const TerrainData& d, const TerrainShapeParams& p, const Vec3& origin,
                                   const Vec3& direction, f32 max_distance) {
    const f32 len = glm::length(direction);
    if (!(len > 0.0f)) {
        return std::nullopt;
    }
    const Vec3 dir = direction / len;
    // Clip to the terrain's bounding box.
    const Vec3 lo(-p.size * 0.5f, terrain_height_value(0, p.max_height), -p.size * 0.5f);
    const Vec3 hi(p.size * 0.5f, terrain_height_value(65535, p.max_height), p.size * 0.5f);
    f32        t0 = 0.0f, t1 = max_distance;
    for (int a = 0; a < 3; ++a) {
        if (std::abs(dir[a]) < 1e-8f) {
            if (origin[a] < lo[a] || origin[a] > hi[a]) {
                return std::nullopt;
            }
            continue;
        }
        f32 ta = (lo[a] - origin[a]) / dir[a], tb = (hi[a] - origin[a]) / dir[a];
        if (ta > tb) {
            std::swap(ta, tb);
        }
        t0 = std::max(t0, ta);
        t1 = std::min(t1, tb);
    }
    if (t0 > t1) {
        return std::nullopt;
    }
    auto above = [&](f32 t) {
        const Vec3 q = origin + dir * t;
        return q.y - terrain_height_at(d, p, q.x, q.z);
    };
    const f32 step  = terrain_cell_size(d, p) * 0.5f;
    f32       prev  = t0;
    f32       value = above(t0);
    if (value == 0.0f) {
        return t0;
    }
    for (f32 t = t0 + step; prev < t1; t += step) {
        const f32 at = std::min(t, t1);
        const f32 v  = above(at);
        if (value > 0.0f && v <= 0.0f) { // crossed from above (rays from underneath see nothing)
            f32 a = prev, b = at;
            for (int i = 0; i < 24; ++i) {
                const f32 m = 0.5f * (a + b);
                (above(m) > 0.0f ? a : b) = m;
            }
            return 0.5f * (a + b);
        }
        prev  = at;
        value = v;
    }
    return std::nullopt;
}

// =================================================================================================
// library
// =================================================================================================
void TerrainLibrary::set_content_root(const std::filesystem::path& root) {
    const std::filesystem::path r = root.lexically_normal();
    if (r != root_) {
        entries_.clear();
        root_ = r;
    }
}

std::filesystem::path TerrainLibrary::file_of(const std::string& relative) const {
    if (relative.empty()) {
        return {};
    }
    const std::filesystem::path rel =
        std::filesystem::path(std::u8string(relative.begin(), relative.end())).lexically_normal();
    if (rel.is_absolute() || rel.has_root_path() || rel.empty() || *rel.begin() == "..") {
        return {};
    }
    return (root_.empty() ? paths::content_dir() : root_) / rel;
}

std::shared_ptr<TerrainData> TerrainLibrary::get(const std::string& relative) {
    if (const auto it = entries_.find(relative); it != entries_.end()) {
        return it->second;
    }
    std::shared_ptr<TerrainData> data;
    const std::filesystem::path  file = file_of(relative);
    if (file.empty()) {
        AE_LOG_ERROR("Terrain", "'{}' is not a path inside content/", relative);
    } else if (auto r = TerrainData::load(file)) {
        data = std::move(*r);
    } else {
        AE_LOG_WARN("Terrain", "{}: {}", relative, r.error().message);
    }
    entries_[relative] = data;
    return data;
}

void TerrainLibrary::put(const std::string& relative, std::shared_ptr<TerrainData> data) {
    entries_[relative] = std::move(data);
}

bool TerrainLibrary::has_unsaved() const {
    return std::any_of(entries_.begin(), entries_.end(),
                       [](const auto& e) { return e.second && e.second->unsaved(); });
}

Result<void> TerrainLibrary::save_unsaved() {
    for (auto& [rel, data] : entries_) {
        if (!data || !data->unsaved()) {
            continue;
        }
        if (auto r = data->save(file_of(rel)); !r) {
            return r.error();
        }
        data->set_unsaved(false);
    }
    return {};
}

void TerrainLibrary::discard_unsaved() {
    std::erase_if(entries_, [](const auto& e) { return !e.second || e.second->unsaved(); });
}

void TerrainLibrary::clear() { entries_.clear(); }

TerrainLibrary& terrain_library() {
    static TerrainLibrary library;
    return library;
}

} // namespace aether::gameplay
