// vk_flicker.h — the GPU side of the flicker watch (flicker.h holds the detector).
#pragma once

#include "aether/rhi/device_ext.h"
#include "aether/rhi/flicker.h"
#include "vk_common.h"

#include <deque>
#include <vector>

namespace aether::rhi::vk {

class VulkanDevice;

// Owned by VulkanDevice. Main thread only.
class FlickerWatch {
public:
    FlickerWatch(VulkanDevice& device, u32 slots) : device_(device), slots_(slots) {}

    bool         enabled() const { return enabled_; }
    void         set_enabled(bool enabled);
    FlickerStats stats() const { return stats_; }

    // Downscales `image` (TRANSFER_SRC_OPTIMAL, left so) into the slot's host buffer.
    void record(VkCommandBuffer cmd, VkImage image, u32 width, u32 height, u32 slot, u64 frame);
    // The slot's GPU work has completed: take its thumbnail and run the detector.
    void collect(u32 slot);
    // Releases textures / buffers (teardown).
    void destroy();

private:
    struct Slot {
        BufferHandle buffer;
        u64          capacity = 0;
        u32          width = 0, height = 0;
        u64          frame   = 0;
        bool         pending = false;
    };
    struct Sample {
        u64          frame = 0;
        FlickerImage image;
    };

    bool ensure_images(u32 width, u32 height);
    void report(const FlickerDetection& d);

    VulkanDevice&      device_;
    std::vector<Slot>  slots_;
    TextureHandle      chain_; // successive halvings (mips): a linear blit is only a box filter at 2:1
    TextureHandle      thumb_;
    u32                source_width_ = 0, source_height_ = 0;
    std::deque<Sample> history_;
    FlickerStats       stats_{};
    u32                reports_      = 0;
    f64                last_summary_ = 0.0;
    bool               enabled_      = false;
};

} // namespace aether::rhi::vk
