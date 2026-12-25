// content_hash.h — cheap 64-bit hashing of frame inputs, used to detect unchanged work (shadow maps,
// GI probes, reflection captures). Feed individual fields, never whole structs with padding.
#pragma once

#include "aether/core/types.h"

#include <cstring>

namespace aether::renderer {

struct ContentHash {
    u64 value = 0xCBF29CE484222325ull;

    void add(u64 v) noexcept {
        value = (value ^ v) * 0x9E3779B97F4A7C15ull;
        value ^= value >> 29;
    }
    // Padding-free data whose size is a multiple of 4 bytes (floats, vectors, matrices).
    void add_bytes(const void* data, usize size) noexcept {
        const auto* p = static_cast<const unsigned char*>(data);
        for (; size >= 8; size -= 8, p += 8) {
            u64 w = 0;
            std::memcpy(&w, p, 8);
            add(w);
        }
        if (size >= 4) {
            u32 w = 0;
            std::memcpy(&w, p, 4);
            add(w);
        }
    }
    template <class T>
    void add_value(const T& v) noexcept {
        static_assert(sizeof(T) % 4 == 0);
        add_bytes(&v, sizeof(T));
    }
};

} // namespace aether::renderer
