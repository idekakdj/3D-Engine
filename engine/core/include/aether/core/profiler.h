// aether/core/profiler.h — CPU frame profiler (additive, not frozen): nested scoped timers
// accumulated per frame, plus the smoothing / text formatting shared with the GPU timings.
//
// new_frame(), ScopedTimer and last_frame() are MAIN THREAD ONLY (one global frame, no locks).
// ProfileSmoother and format_profile() are plain values / pure functions.
#pragma once

#include "aether/core/types.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace aether::profile {

// One measured zone. Rows are in pre-order: children follow their parent with depth + 1.
struct Row {
    std::string name;
    u32         depth = 0;
    f64         ms    = 0.0;
};

// Publishes the zones recorded since the previous call as last_frame().
void new_frame();
// The most recently completed frame.
[[nodiscard]] const std::vector<Row>& last_frame();

// Times its own lifetime. The same name under the same parent accumulates within a frame.
class ScopedTimer {
public:
    explicit ScopedTimer(const char* name);
    ~ScopedTimer();
    ScopedTimer(const ScopedTimer&)            = delete;
    ScopedTimer& operator=(const ScopedTimer&) = delete;

private:
    usize index_      = 0;
    u64   generation_ = 0;
    f64   start_      = 0.0;
};

// Exponential moving average per zone (identified by its path of names). A zone missing from a
// frame counts as 0 ms and is forgotten after `kForgetAfter` frames.
class ProfileSmoother {
public:
    static constexpr u32 kForgetAfter = 120;

    void                                  add(std::span<const Row> frame, f64 alpha = 0.05);
    [[nodiscard]] const std::vector<Row>& rows() const { return rows_; }

private:
    std::vector<Row>         rows_;
    std::vector<std::string> paths_;  // parallel to rows_
    std::vector<u32>         missed_; // parallel to rows_
};

// Plain-text table: "<title>\n  <name, indented by depth>  <ms> ms\n...".
[[nodiscard]] std::string format_profile(std::string_view title, std::span<const Row> rows);

// Sum of the depth-0 rows.
[[nodiscard]] f64 top_level_ms(std::span<const Row> rows);

} // namespace aether::profile
