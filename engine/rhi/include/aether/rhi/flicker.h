// aether/rhi/flicker.h — the flicker watch's pure parts (additive, not frozen): flash
// detection on small frame thumbnails and a tiny PNG encoder. No GPU needed.
//
// The watch itself (device_ext.h: set_flicker_watch) downscales every final swapchain image,
// reads it back without stalling and feeds consecutive thumbnails to detect_flicker().
// Thread-safe (no state).
#pragma once

#include "aether/core/types.h"

#include <optional>
#include <span>
#include <vector>

namespace aether::rhi {

// Tightly packed RGBA8, width * height * 4 bytes. Alpha is ignored by the detector.
struct FlickerImage {
    u32             width  = 0;
    u32             height = 0;
    std::vector<u8> rgba8;
};

enum class FlickerKind {
    Flash,      // A -> B.. -> A: a few frames differ strongly, then the picture returns
    BlankFlash, // the same, with B near-black / a single colour
    Blank,      // the picture went near-black / single-colour and stayed there
};
[[nodiscard]] const char* flicker_kind_name(FlickerKind kind);

// Differences are mean absolute RGB differences per tile, in 0..255 units.
struct FlickerParams {
    u32 tiles_x               = 16;
    u32 tiles_y               = 9;
    f32 changed_threshold     = 12.0f; // a tile "differs strongly" above this
    f32 match_threshold       = 5.0f;  // a tile "matches again" below this
    f32 min_changed_fraction  = 0.12f; // of all tiles: a cursor or a small object is not a flash
    f32 min_returned_fraction = 0.75f; // of the changed tiles: motion does not come back
    u32 max_flash_frames      = 3;
};

struct FlickerDetection {
    FlickerKind kind              = FlickerKind::Flash;
    u32         flash_frames      = 0;    // length of the odd run (Blank: frames blank so far)
    f32         changed_fraction  = 0.0f; // tiles that differed from the frame before the run
    f32         returned_fraction = 0.0f; // of those, tiles that came back
};

// Near-black, or (almost) one single colour: a cleared or never-drawn image.
[[nodiscard]] bool is_blank_image(const FlickerImage& image);

// `history` holds consecutive frames, oldest first; the newest is history.back(). Returns a
// detection that COMPLETES with the newest frame: for a flash, the odd run is the
// `flash_frames` frames before it and history[size - 2 - flash_frames] is the "before" frame.
// Frames of differing size never match each other.
[[nodiscard]] std::optional<FlickerDetection> detect_flicker(std::span<const FlickerImage* const> history,
                                                             const FlickerParams&                 params = {});

// Uncompressed (stored deflate) 8-bit RGB PNG. Empty on a malformed image.
[[nodiscard]] std::vector<u8> encode_png(const FlickerImage& image);

} // namespace aether::rhi
