// flicker.cpp — flash detection on frame thumbnails + a minimal PNG writer (flicker.h).
#include "aether/rhi/flicker.h"

#include <cmath>
#include <algorithm>
#include <array>
#include <cstdlib>

namespace aether::rhi {
namespace {

bool well_formed(const FlickerImage& i) {
    return i.width > 0 && i.height > 0 && i.rgba8.size() == static_cast<usize>(i.width) * i.height * 4;
}

// Mean absolute RGB difference of every tile (255 everywhere when the sizes differ).
std::vector<f32> tile_differences(const FlickerImage& a, const FlickerImage& b, u32 tx, u32 ty) {
    std::vector<f32> out(static_cast<usize>(tx) * ty, 255.0f);
    if (a.width != b.width || a.height != b.height) {
        return out;
    }
    for (u32 t = 0; t < tx * ty; ++t) {
        const u32 x0 = (t % tx) * a.width / tx, x1 = (t % tx + 1) * a.width / tx;
        const u32 y0 = (t / tx) * a.height / ty, y1 = (t / tx + 1) * a.height / ty;
        u64       sum = 0;
        for (u32 y = y0; y < y1; ++y) {
            for (u32 x = x0; x < x1; ++x) {
                const usize p = (static_cast<usize>(y) * a.width + x) * 4;
                for (usize c = 0; c < 3; ++c) {
                    sum += static_cast<u64>(std::abs(static_cast<int>(a.rgba8[p + c]) - static_cast<int>(b.rgba8[p + c])));
                }
            }
        }
        const u64 count = static_cast<u64>(x1 - x0) * (y1 - y0) * 3;
        out[t]          = count > 0 ? static_cast<f32>(sum) / static_cast<f32>(count) : 0.0f;
    }
    return out;
}

void put_be32(std::vector<u8>& out, u32 v) {
    out.push_back(static_cast<u8>(v >> 24));
    out.push_back(static_cast<u8>(v >> 16));
    out.push_back(static_cast<u8>(v >> 8));
    out.push_back(static_cast<u8>(v));
}

void put_chunk(std::vector<u8>& out, const char (&type)[5], const std::vector<u8>& data) {
    put_be32(out, static_cast<u32>(data.size()));
    const usize start = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    u32 crc = 0xFFFFFFFFu;
    for (usize i = start; i < out.size(); ++i) {
        crc ^= out[i];
        for (int k = 0; k < 8; ++k) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    put_be32(out, ~crc);
}

} // namespace

const char* flicker_kind_name(FlickerKind kind) {
    switch (kind) {
    case FlickerKind::Flash: return "flash";
    case FlickerKind::BlankFlash: return "blank flash";
    case FlickerKind::Blank: return "blank";
    }
    return "?";
}

bool is_blank_image(const FlickerImage& image) {
    if (!well_formed(image)) {
        return false;
    }
    const usize        pixels = static_cast<usize>(image.width) * image.height;
    std::array<u64, 3> sum{};
    usize              dark = 0;
    for (usize p = 0; p < pixels * 4; p += 4) {
        const u8 r = image.rgba8[p], g = image.rgba8[p + 1], b = image.rgba8[p + 2];
        sum[0] += r;
        sum[1] += g;
        sum[2] += b;
        dark += std::max({ r, g, b }) < 8 ? 1u : 0u;
    }
    if (dark * 100 >= pixels * 98) {
        return true;
    }
    usize uniform = 0;
    for (usize p = 0; p < pixels * 4; p += 4) {
        bool near_mean = true;
        for (usize c = 0; c < 3; ++c) {
            near_mean &= std::abs(static_cast<int>(image.rgba8[p + c]) - static_cast<int>(sum[c] / pixels)) <= 3;
        }
        uniform += near_mean ? 1u : 0u;
    }
    return uniform * 1000 >= pixels * 995;
}

std::optional<FlickerDetection> detect_flicker(std::span<const FlickerImage* const> history,
                                               const FlickerParams&                 params) {
    const usize n     = history.size();
    const u32   tiles = params.tiles_x * params.tiles_y;
    if (n < 2 || tiles == 0) {
        return std::nullopt;
    }
    const FlickerImage& c = *history[n - 1];

    // A -> B x run -> C, shortest run first.
    for (u32 run = 1; run <= params.max_flash_frames && run + 2 <= n; ++run) {
        const FlickerImage& a = *history[n - 2 - run];
        std::vector<u8>     changed(tiles, 1);
        bool                all_blank = true;
        for (u32 k = 0; k < run; ++k) {
            const FlickerImage&    b    = *history[n - 2 - k];
            const std::vector<f32> diff = tile_differences(a, b, params.tiles_x, params.tiles_y);
            for (u32 t = 0; t < tiles; ++t) {
                changed[t] = changed[t] && diff[t] > params.changed_threshold;
            }
            all_blank &= is_blank_image(b);
        }
        const std::vector<f32> back     = tile_differences(a, c, params.tiles_x, params.tiles_y);
        u32                    n_changed = 0, n_returned = 0, n_matching = 0;
        for (u32 t = 0; t < tiles; ++t) {
            const bool match = back[t] < params.match_threshold;
            n_matching += match ? 1u : 0u;
            n_changed += changed[t];
            n_returned += changed[t] && match ? 1u : 0u;
        }
        const f32 changed_f  = static_cast<f32>(n_changed) / static_cast<f32>(tiles);
        const f32 returned_f = n_changed > 0 ? static_cast<f32>(n_returned) / static_cast<f32>(n_changed) : 0.0f;
        const bool strong    = changed_f >= params.min_changed_fraction && returned_f >= params.min_returned_fraction;
        // A dark UI turning black barely changes per tile: judge blank runs by the return alone.
        const bool blank = all_blank && !is_blank_image(a) &&
                           static_cast<f32>(n_matching) >= params.min_returned_fraction * static_cast<f32>(tiles);
        if (strong || blank) {
            return FlickerDetection{ all_blank ? FlickerKind::BlankFlash : FlickerKind::Flash, run, changed_f,
                                     returned_f };
        }
    }

    // Went blank and stayed: reported once, when the run gets too long to be a flash.
    const usize blank_run = params.max_flash_frames + 1;
    if (n > blank_run && !is_blank_image(*history[n - 1 - blank_run])) {
        for (usize k = 0; k < blank_run; ++k) {
            if (!is_blank_image(*history[n - 1 - k])) {
                return std::nullopt;
            }
        }
        return FlickerDetection{ FlickerKind::Blank, static_cast<u32>(blank_run), 1.0f, 0.0f };
    }
    return std::nullopt;
}

std::vector<u8> encode_png(const FlickerImage& image) {
    if (!well_formed(image)) {
        return {};
    }
    std::vector<u8> raw; // every row: filter byte 0 + RGB
    raw.reserve(static_cast<usize>(image.height) * (static_cast<usize>(image.width) * 3 + 1));
    for (u32 y = 0; y < image.height; ++y) {
        raw.push_back(0);
        for (u32 x = 0; x < image.width; ++x) {
            const u8* p = &image.rgba8[(static_cast<usize>(y) * image.width + x) * 4];
            raw.insert(raw.end(), p, p + 3);
        }
    }
    u32 s1 = 1, s2 = 0; // adler32
    for (const u8 v : raw) {
        s1 = (s1 + v) % 65521;
        s2 = (s2 + s1) % 65521;
    }
    std::vector<u8> zlib{ 0x78, 0x01 };
    for (usize off = 0; off < raw.size(); off += 65535) {
        const usize len = std::min<usize>(raw.size() - off, 65535);
        zlib.push_back(off + len == raw.size() ? 1 : 0);
        zlib.push_back(static_cast<u8>(len));
        zlib.push_back(static_cast<u8>(len >> 8));
        zlib.push_back(static_cast<u8>(~len));
        zlib.push_back(static_cast<u8>(~len >> 8));
        zlib.insert(zlib.end(), raw.begin() + static_cast<std::ptrdiff_t>(off),
                    raw.begin() + static_cast<std::ptrdiff_t>(off + len));
    }
    put_be32(zlib, (s2 << 16) | s1);

    std::vector<u8> ihdr;
    put_be32(ihdr, image.width);
    put_be32(ihdr, image.height);
    ihdr.insert(ihdr.end(), { 8, 2, 0, 0, 0 }); // 8 bit, truecolour

    std::vector<u8> out{ 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    put_chunk(out, "IHDR", ihdr);
    put_chunk(out, "IDAT", zlib);
    put_chunk(out, "IEND", {});
    return out;
}

} // namespace aether::rhi
