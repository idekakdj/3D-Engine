// aether/rhi/device_ext.h — runtime device controls not covered by device.h (additive).
//
// Main thread only. All functions take the Device returned by rhi::create_device().
#pragma once

#include "aether/core/profiler.h"
#include "aether/core/types.h"
#include "aether/rhi/device.h"

#include <string>
#include <vector>

namespace aether::rhi {

// Present mode: vsync=true -> FIFO; false -> MAILBOX, else IMMEDIATE, else FIFO.
// Takes effect at the next begin_frame() (the swapchain is recreated).
void               set_vsync(Device& device, bool enabled);
[[nodiscard]] bool vsync(const Device& device);

struct DeviceInfo {
    std::string adapter_name;
    std::string driver_name;     // e.g. "Intel Corporation"
    std::string driver_version;  // vendor-decoded / driver info string
    std::string api_version;     // e.g. "1.4.356"
    std::string present_mode;    // current swapchain present mode
    u32         swapchain_images = 0;
    u64         device_local_bytes = 0;
};
[[nodiscard]] DeviceInfo device_info(const Device& device);

// GPU -> CPU readback (golden-image tests, screenshots). Copies mip 0 / layer 0 of an 8-bit,
// 4-channel colour texture (RGBA8/BGRA8, Unorm or Srgb) into tightly packed RGBA8 bytes (BGRA
// is swizzled; values are returned as stored, i.e. still display-encoded for Srgb/OETF'd
// targets). The texture needs TextureUsage::TransferSrc and must be in `state`, which it is
// returned to. Blocks until the GPU finished (immediate_submit): call it outside
// begin_frame()/end_frame(), after the work that wrote the texture was submitted.
struct TextureReadback {
    u32             width  = 0;
    u32             height = 0;
    std::vector<u8> rgba8; // width * height * 4
};
[[nodiscard]] Result<TextureReadback> read_texture_rgba8(Device& device, TextureHandle texture,
                                                         ResourceState state);

// Flicker watch (flicker.h): every frame the final swapchain image is downscaled and read back
// (no stall); flashes are logged and written to <cache_dir>/flicker/. Also enabled by
// AETHER_FLICKER_WATCH=1. Related environment variables, read at device creation:
// AETHER_FLICKER_INJECT=<frame index> blacks out that frame's final image (test hook),
// AETHER_PRESENT_MODE=fifo|mailbox|immediate overrides the vsync choice.
void               set_flicker_watch(Device& device, bool enabled);
[[nodiscard]] bool flicker_watch(const Device& device);

struct FlickerStats {
    u64 frames_checked = 0;
    u32 flashes        = 0;
};
[[nodiscard]] FlickerStats flicker_stats(const Device& device);

// GPU time of the debug groups (CommandList::push_debug_group, three nesting levels) of the most
// recently completed frame, in recording order. Empty without timestamp support.
[[nodiscard]] std::vector<profile::Row> gpu_zones(const Device& device);

} // namespace aether::rhi
