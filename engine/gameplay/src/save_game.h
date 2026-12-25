// save_game.h — PRIVATE: the in-memory save data and its slot files.
//
// The store is a flat key -> JSON value map that survives scene changes. write(slot) puts it in
// <root>/<slot>.json ({"format": "aether.save", "version": 1, "data": {...}}) through a temporary
// file and a rename, so a crash never leaves a half-written save. read(slot) replaces the store.
// A missing, oversized or corrupt file is a warning and `false`, never a crash.
#pragma once

#include "aether/core/types.h"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace aether::gameplay {

inline constexpr u32   kSaveVersion   = 1;
inline constexpr usize kMaxSaveBytes  = usize{ 4 } << 20;
inline constexpr usize kMaxSaveKeys   = 4096;
inline constexpr usize kMaxSaveString = 64 * 1024;
inline constexpr u32   kMaxSaveDepth  = 32; // JSON nesting of one value

// A file / folder name safe on every platform: [A-Za-z0-9 _-], at most 64 characters, never a
// reserved device name. Empty when nothing usable remains.
[[nodiscard]] std::string sanitize_save_name(std::string_view name);

class SaveStore {
public:
    void set_root(std::filesystem::path root) { root_ = std::move(root); }
    [[nodiscard]] const std::filesystem::path& root() const { return root_; }

    bool set(const std::string& key, nlohmann::json value); // false: too many keys
    [[nodiscard]] const nlohmann::json* get(const std::string& key) const;
    bool erase_key(const std::string& key) { return data_.erase(key) > 0; }
    void clear() { data_.clear(); }

    // `slot` is sanitised. All warn and return false on failure.
    [[nodiscard]] bool write(std::string_view slot) const;
    [[nodiscard]] bool read(std::string_view slot);
    bool               erase_slot(std::string_view slot);
    [[nodiscard]] std::vector<std::string> slots() const; // sorted

private:
    [[nodiscard]] std::filesystem::path file_of(std::string_view slot) const; // empty: bad name

    std::filesystem::path root_;
    nlohmann::json        data_ = nlohmann::json::object();
};

} // namespace aether::gameplay
