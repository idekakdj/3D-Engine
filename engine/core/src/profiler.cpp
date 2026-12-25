// profiler.cpp — CPU frame profiler (profiler.h).
#include "aether/core/profiler.h"

#include <algorithm>
#include <chrono>
#include <format>

namespace aether::profile {
namespace {

struct Node {
    std::string name;
    usize       parent = 0; // index + 1 of the parent; 0 = top level
    u32         depth  = 0;
    f64         ms     = 0.0;
};

struct State {
    std::vector<Node> current;
    std::vector<Row>  published;
    usize             open       = 0; // index + 1 of the innermost open zone
    u64               generation = 0;
};

State& state() {
    static State s;
    return s;
}

f64 clock_ms() {
    return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Depth-first, so a child first seen late still sits under its parent.
void publish(const std::vector<Node>& nodes, usize parent, std::vector<Row>& out) {
    for (usize i = 0; i < nodes.size(); ++i) {
        if (nodes[i].parent == parent) {
            out.push_back({ nodes[i].name, nodes[i].depth, nodes[i].ms });
            publish(nodes, i + 1, out);
        }
    }
}

} // namespace

void new_frame() {
    State& s = state();
    s.published.clear();
    publish(s.current, 0, s.published);
    s.current.clear();
    s.open = 0;
    ++s.generation;
}

const std::vector<Row>& last_frame() {
    return state().published;
}

ScopedTimer::ScopedTimer(const char* name) {
    State& s = state();
    usize  i = 0;
    while (i < s.current.size() && (s.current[i].parent != s.open || s.current[i].name != name)) {
        ++i;
    }
    if (i == s.current.size()) {
        const u32 depth = s.open == 0 ? 0u : s.current[s.open - 1].depth + 1;
        s.current.push_back({ name, s.open, depth, 0.0 });
    }
    index_      = i;
    generation_ = s.generation;
    s.open      = i + 1;
    start_      = clock_ms();
}

ScopedTimer::~ScopedTimer() {
    State& s = state();
    if (generation_ != s.generation) {
        return; // new_frame() ran while this zone was open: dropped
    }
    s.current[index_].ms += clock_ms() - start_;
    s.open = s.current[index_].parent;
}

void ProfileSmoother::add(std::span<const Row> frame, f64 alpha) {
    std::vector<std::string> stack;
    std::vector<u8>          seen(rows_.size(), 0);
    usize                    cursor = 0; // new zones go after the previously matched one
    for (const Row& r : frame) {
        stack.resize(std::min<usize>(stack.size(), r.depth));
        std::string path = (stack.empty() ? std::string() : stack.back() + "/") + r.name;
        stack.push_back(path);
        const auto it = std::find(paths_.begin(), paths_.end(), path);
        if (it != paths_.end()) {
            const usize i = static_cast<usize>(it - paths_.begin());
            rows_[i].ms += (r.ms - rows_[i].ms) * alpha;
            seen[i]    = 1;
            missed_[i] = 0;
            cursor     = i + 1;
        } else {
            const auto at = static_cast<std::ptrdiff_t>(cursor);
            rows_.insert(rows_.begin() + at, r);
            paths_.insert(paths_.begin() + at, std::move(path));
            missed_.insert(missed_.begin() + at, 0u);
            seen.insert(seen.begin() + at, u8{ 1 });
            ++cursor;
        }
    }
    for (usize i = rows_.size(); i-- > 0;) {
        if (seen[i]) {
            continue;
        }
        rows_[i].ms -= rows_[i].ms * alpha;
        if (++missed_[i] > kForgetAfter) {
            const auto at = static_cast<std::ptrdiff_t>(i);
            rows_.erase(rows_.begin() + at);
            paths_.erase(paths_.begin() + at);
            missed_.erase(missed_.begin() + at);
        }
    }
}

std::string format_profile(std::string_view title, std::span<const Row> rows) {
    std::string out(title);
    out += '\n';
    for (const Row& r : rows) {
        const std::string label = std::string(2 + 2 * static_cast<usize>(r.depth), ' ') + r.name;
        out += std::format("{:<36} {:8.3f} ms\n", label, r.ms);
    }
    return out;
}

f64 top_level_ms(std::span<const Row> rows) {
    f64 sum = 0.0;
    for (const Row& r : rows) {
        sum += r.depth == 0 ? r.ms : 0.0;
    }
    return sum;
}

} // namespace aether::profile
