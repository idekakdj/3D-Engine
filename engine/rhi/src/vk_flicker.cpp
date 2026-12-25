// vk_flicker.cpp — flicker watch: thumbnail blit + readback, reports, and the device's
// diagnostics glue (environment switches, event history).
#include "vk_flicker.h"

#include "aether/core/log.h"
#include "aether/core/paths_ext.h"
#include "aether/core/time.h"
#include "vk_convert.h"
#include "vk_device.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <format>
#include <fstream>

namespace aether::rhi::vk {
namespace {

constexpr u32   kThumbWidth    = 160;
constexpr u32   kMaxReports    = 10;
constexpr usize kHistory       = 8;
constexpr usize kMaxEvents     = 48;
constexpr f64   kSummaryPeriod = 10.0;

void barrier(VkCommandBuffer cmd, VkImage image, ResourceState from, ResourceState to, u32 mip = 0) {
    const VkImageMemoryBarrier2 b = make_image_barrier(image, VK_IMAGE_ASPECT_COLOR_BIT, from, to, mip, 1, 0, 1);
    VkDependencyInfo            dep{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers    = &b;
    vkCmdPipelineBarrier2(cmd, &dep);
}

void blit(VkCommandBuffer cmd, VkImage src, u32 src_mip, u32 sw, u32 sh, VkImage dst, u32 dst_mip, u32 dw, u32 dh) {
    VkImageBlit region{};
    region.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, src_mip, 0, 1 };
    region.srcOffsets[1]  = { static_cast<i32>(sw), static_cast<i32>(sh), 1 };
    region.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, dst_mip, 0, 1 };
    region.dstOffsets[1]  = { static_cast<i32>(dw), static_cast<i32>(dh), 1 };
    vkCmdBlitImage(cmd, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                   &region, VK_FILTER_LINEAR);
}

std::string timestamp_now() {
    const std::time_t t = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm           tm{};
#if defined(_WIN32)
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char text[32] = {};
    std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S", &tm);
    return text;
}

} // namespace

// ---------------------------------------------------------------------------------------
// FlickerWatch
// ---------------------------------------------------------------------------------------

void FlickerWatch::set_enabled(bool enabled) {
    if (enabled == enabled_) {
        return;
    }
    enabled_ = enabled;
    history_.clear();
    last_summary_ = now_seconds();
    AE_LOG_INFO("RHI", "flicker watch {} ({} frames checked, {} flashes so far)", enabled ? "on" : "off",
                stats_.frames_checked, stats_.flashes);
}

bool FlickerWatch::ensure_images(u32 width, u32 height) {
    if (width == source_width_ && height == source_height_ && thumb_) {
        return true;
    }
    if (chain_) device_.destroy(chain_);
    if (thumb_) device_.destroy(thumb_);
    chain_ = {};
    thumb_ = {};

    const u32 th = std::clamp((kThumbWidth * height + width / 2) / std::max(width, 1u), 32u, 320u);
    TextureDesc d;
    d.format     = Format::BGRA8Unorm;
    d.usage      = TextureUsage::TransferSrc | TextureUsage::TransferDst | TextureUsage::Sampled;
    d.width      = kThumbWidth;
    d.height     = th;
    d.debug_name = "flicker thumbnail";
    thumb_       = device_.create_texture(d);

    // Halve while the next level is still at least as large as the thumbnail.
    d.width      = width / 2;
    d.height     = height / 2;
    d.mip_levels = 0;
    while ((d.width >> d.mip_levels) >= kThumbWidth && (d.height >> d.mip_levels) >= th) {
        ++d.mip_levels;
    }
    if (d.mip_levels > 0) {
        d.debug_name = "flicker downscale";
        chain_       = device_.create_texture(d);
    }
    source_width_  = width;
    source_height_ = height;
    return static_cast<bool>(thumb_);
}

void FlickerWatch::record(VkCommandBuffer cmd, VkImage image, u32 width, u32 height, u32 slot, u64 frame) {
    if (!ensure_images(width, height)) {
        return;
    }
    const TextureRecord* thumb = device_.texture(thumb_);
    const u32            tw = thumb->desc.width, th = thumb->desc.height;
    Slot&                s = slots_[slot];
    const u64            bytes = static_cast<u64>(tw) * th * 4;
    if (s.capacity < bytes) {
        if (s.buffer) device_.destroy(s.buffer);
        BufferDesc b;
        b.size       = bytes;
        b.usage      = BufferUsage::TransferDst;
        b.memory     = MemoryUsage::GpuToCpu;
        b.debug_name = "flicker readback";
        s.buffer     = device_.create_buffer(b);
        s.capacity   = device_.buffer(s.buffer) ? bytes : 0;
        if (s.capacity == 0) {
            return;
        }
    }

    VkImage src     = image;
    u32     src_mip = 0, sw = width, sh = height;
    if (const TextureRecord* chain = chain_ ? device_.texture(chain_) : nullptr) {
        for (u32 mip = 0; mip < chain->desc.mip_levels; ++mip) {
            const u32 dw = std::max(1u, chain->desc.width >> mip), dh = std::max(1u, chain->desc.height >> mip);
            barrier(cmd, chain->image, ResourceState::Undefined, ResourceState::TransferDst, mip);
            blit(cmd, src, src_mip, sw, sh, chain->image, mip, dw, dh);
            barrier(cmd, chain->image, ResourceState::TransferDst, ResourceState::TransferSrc, mip);
            src     = chain->image;
            src_mip = mip;
            sw      = dw;
            sh      = dh;
        }
    }
    barrier(cmd, thumb->image, ResourceState::Undefined, ResourceState::TransferDst);
    blit(cmd, src, src_mip, sw, sh, thumb->image, 0, tw, th);
    barrier(cmd, thumb->image, ResourceState::TransferDst, ResourceState::TransferSrc);

    // The slot's previous copy was read by the CPU after a timeline wait; say so in the queue
    // too (validation 1.3 does not follow timeline waits and reports a write-after-write).
    VkMemoryBarrier2 reuse{ VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
    reuse.srcStageMask  = VK_PIPELINE_STAGE_2_HOST_BIT | VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    reuse.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT; // with ALL_TRANSFER; HOST only orders
    reuse.dstStageMask  = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    reuse.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    VkDependencyInfo dep{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
    dep.memoryBarrierCount = 1;
    dep.pMemoryBarriers    = &reuse;
    vkCmdPipelineBarrier2(cmd, &dep);

    VkBufferImageCopy region{};
    region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    region.imageExtent      = { tw, th, 1 };
    vkCmdCopyImageToBuffer(cmd, thumb->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, device_.buffer(s.buffer)->buffer, 1,
                           &region);
    s.width   = tw; // the frame's final barrier (end_frame) makes the copy host-visible
    s.height  = th;
    s.frame   = frame;
    s.pending = true;
}

void FlickerWatch::collect(u32 slot) {
    Slot& s = slots_[slot];
    if (!s.pending) {
        return;
    }
    s.pending = false;
    device_.invalidate_host(s.buffer);
    const BufferRecord* buffer = device_.buffer(s.buffer);
    if (!enabled_ || buffer == nullptr || buffer->mapped == nullptr) {
        return;
    }
    Sample sample;
    sample.frame        = s.frame;
    sample.image.width  = s.width;
    sample.image.height = s.height;
    sample.image.rgba8.resize(static_cast<usize>(s.width) * s.height * 4);
    std::memcpy(sample.image.rgba8.data(), buffer->mapped, sample.image.rgba8.size());
    for (usize i = 0; i + 3 < sample.image.rgba8.size(); i += 4) {
        std::swap(sample.image.rgba8[i], sample.image.rgba8[i + 2]); // BGRA -> RGBA
    }

    if (!history_.empty() && history_.back().frame + 1 != sample.frame) {
        history_.clear(); // the detector wants consecutive frames
    }
    history_.push_back(std::move(sample));
    if (history_.size() > kHistory) {
        history_.pop_front();
    }
    ++stats_.frames_checked;

    std::vector<const FlickerImage*> images;
    for (const Sample& h : history_) {
        images.push_back(&h.image);
    }
    if (const auto d = detect_flicker(images)) {
        report(*d);
    }
    if (const f64 now = now_seconds(); now - last_summary_ >= kSummaryPeriod) {
        last_summary_ = now;
        AE_LOG_INFO("RHI", "flicker watch: {} frames checked, {} flashes", stats_.frames_checked, stats_.flashes);
    }
}

void FlickerWatch::report(const FlickerDetection& d) {
    ++stats_.flashes;
    if (reports_ >= kMaxReports) {
        return; // counted (see the periodic summary), no longer written
    }
    ++reports_;

    // Blank (persistent) has no "after": before = last good frame, flash = first blank one.
    const bool    persistent = d.kind == FlickerKind::Blank;
    const usize   n          = history_.size();
    const usize   before     = persistent ? n - 1 - d.flash_frames : n - 2 - d.flash_frames;
    const Sample& a          = history_[before];
    const Sample& b          = history_[before + 1];
    const Sample& c          = history_.back();

    const std::filesystem::path dir =
        paths::cache_dir() / "flicker" / std::format("{}-frame{}", timestamp_now(), b.frame);
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    auto write = [&](const char* name, const void* data, usize size) {
        std::ofstream file(dir / name, std::ios::binary);
        file.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
        if (!file) {
            AE_LOG_WARN("RHI", "flicker watch: cannot write {}", paths::to_utf8(dir / name));
        }
    };
    for (const auto& [name, sample] :
         { std::pair{ "before.png", &a }, std::pair{ "flash.png", &b }, std::pair{ "after.png", &c } }) {
        const std::vector<u8> png = encode_png(sample->image);
        write(name, png.data(), png.size());
    }
    const std::string text = std::format(
        "kind: {}\nflash frame: {} ({} frame(s))\nbefore frame: {}\nafter frame: {}\n"
        "changed tiles: {:.0f} %, of which returned: {:.0f} %\nflashes this run: {}, frames checked: {}\n\n{}",
        flicker_kind_name(d.kind), b.frame, d.flash_frames, a.frame, c.frame, d.changed_fraction * 100.0f,
        d.returned_fraction * 100.0f, stats_.flashes, stats_.frames_checked, device_.recent_history());
    write("report.txt", text.data(), text.size());
    AE_LOG_WARN("RHI", "flicker watch: {} at frame {} ({} frame(s), {:.0f} % of the picture changed): {}{}",
                flicker_kind_name(d.kind), b.frame, d.flash_frames, d.changed_fraction * 100.0f, paths::to_utf8(dir),
                reports_ == kMaxReports ? " (report limit reached)" : "");
}

void FlickerWatch::destroy() {
    if (enabled_) {
        AE_LOG_INFO("RHI", "flicker watch: {} frames checked, {} flashes", stats_.frames_checked, stats_.flashes);
    }
    if (chain_) device_.destroy(chain_);
    if (thumb_) device_.destroy(thumb_);
    for (Slot& s : slots_) {
        if (s.buffer) device_.destroy(s.buffer);
        s = {};
    }
    chain_   = {};
    thumb_   = {};
    enabled_ = false;
}

// ---------------------------------------------------------------------------------------
// VulkanDevice diagnostics
// ---------------------------------------------------------------------------------------

void VulkanDevice::init_diagnostics() {
    if (const char* v = std::getenv("AETHER_PRESENT_MODE"); v != nullptr && *v != '\0') {
        const std::string_view mode = v;
        if (mode == "fifo") forced_present_mode_ = VK_PRESENT_MODE_FIFO_KHR;
        else if (mode == "mailbox") forced_present_mode_ = VK_PRESENT_MODE_MAILBOX_KHR;
        else if (mode == "immediate") forced_present_mode_ = VK_PRESENT_MODE_IMMEDIATE_KHR;
        else AE_LOG_WARN("RHI", "AETHER_PRESENT_MODE='{}' ignored (fifo|mailbox|immediate)", mode);
    }
    if (const char* v = std::getenv("AETHER_FLICKER_INJECT"); v != nullptr && *v != '\0') {
        inject_frame_ = std::strtoull(v, nullptr, 10);
    }
    watch_ = std::make_unique<FlickerWatch>(*this, static_cast<u32>(frames_.size()));
    if (const char* v = std::getenv("AETHER_FLICKER_WATCH"); v != nullptr && v[0] == '1') {
        watch_->set_enabled(true);
    }
}

void VulkanDevice::set_flicker_watch(bool enabled) {
    if (enabled && !swapchain_textures_.empty() &&
        !any(textures_.get(swapchain_textures_[0])->desc.usage & TextureUsage::TransferSrc)) {
        AE_LOG_WARN("RHI", "flicker watch: this surface's images cannot be read (no TRANSFER_SRC)");
        return;
    }
    watch_->set_enabled(enabled);
}

bool VulkanDevice::flicker_watch_enabled() const {
    return watch_ && watch_->enabled();
}

FlickerStats VulkanDevice::flicker_stats() const {
    return watch_ ? watch_->stats() : FlickerStats{};
}

void VulkanDevice::note_event(std::string text) {
    std::lock_guard lock(events_mutex_);
    events_.push_back(std::format("[{:.3f} s] frame {}: {}", now_seconds(), frame_index_, text));
    if (events_.size() > kMaxEvents) {
        events_.pop_front();
    }
}

std::string VulkanDevice::recent_history() const {
    const DeviceInfo i = info();
    std::string out = std::format("adapter: {} / {} {}\nswapchain: {}x{}, {} images, {}, {} frames in flight\n\n",
                                  i.adapter_name, i.driver_name, i.driver_version, swapchain_extent_.width,
                                  swapchain_extent_.height, i.swapchain_images, i.present_mode, frames_.size());
    out += "frames (time at present, interval, present result, swapchain generation):\n";
    f64 previous = 0.0;
    for (const FrameRecord& f : frame_records_) {
        out += std::format("  {}  {:.4f} s  {:6.2f} ms  {}  sc{}{}\n", f.frame, f.time,
                           previous > 0.0 ? (f.time - previous) * 1000.0 : 0.0,
                           f.present == VK_SUCCESS ? "OK" : result_string(f.present), f.swapchain,
                           f.injected ? "  INJECTED" : "");
        previous = f.time;
    }
    out += std::format("last GPU frame time: {:.3f} ms\n\nevents (swapchain, textures):\n", last_stats_.gpu_time_ms);
    std::lock_guard lock(events_mutex_);
    for (const std::string& e : events_) {
        out += "  " + e + "\n";
    }
    return out;
}

} // namespace aether::rhi::vk
