// save_game.cpp — save slot files (see save_game.h).
#include "save_game.h"

#include "aether/core/log.h"
#include "aether/core/paths_ext.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <thread>

namespace aether::gameplay {

namespace fs = std::filesystem;

std::string sanitize_save_name(std::string_view name) {
    std::string out;
    for (const char c : name) {
        const auto u = static_cast<unsigned char>(c);
        if (out.size() < 64) {
            out += (u < 128 && std::isalnum(u)) || c == '_' || c == '-' || c == ' ' ? c : '_';
        }
    }
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    while (!out.empty() && out.front() == ' ') {
        out.erase(out.begin());
    }
    if (out.find_first_not_of("_ -") == std::string::npos) {
        return {};
    }
    std::string upper = out;
    for (char& c : upper) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    const bool numbered = upper.size() == 4 && (upper.starts_with("COM") || upper.starts_with("LPT")) &&
                          std::isdigit(static_cast<unsigned char>(upper[3]));
    if (upper == "CON" || upper == "PRN" || upper == "AUX" || upper == "NUL" || numbered) {
        out.insert(out.begin(), '_');
    }
    return out;
}

bool SaveStore::set(const std::string& key, nlohmann::json value) {
    if (data_.size() >= kMaxSaveKeys && !data_.contains(key)) {
        return false;
    }
    data_[key] = std::move(value);
    return true;
}

const nlohmann::json* SaveStore::get(const std::string& key) const {
    const auto it = data_.find(key);
    return it != data_.end() ? &*it : nullptr;
}

fs::path SaveStore::file_of(std::string_view slot) const {
    const std::string name = sanitize_save_name(slot);
    return name.empty() || root_.empty() ? fs::path{} : root_ / (name + ".json");
}

bool SaveStore::write(std::string_view slot) const {
    const fs::path file = file_of(slot);
    if (file.empty()) {
        AE_LOG_WARN("Save", "unusable slot name");
        return false;
    }
    const nlohmann::json doc{ { "format", "aether.save" }, { "version", kSaveVersion }, { "data", data_ } };
    const std::string    text = doc.dump(1, ' ', false, nlohmann::json::error_handler_t::replace);
    if (text.size() > kMaxSaveBytes) {
        AE_LOG_WARN("Save", "not saved: {} bytes is over the {} byte limit", text.size(), kMaxSaveBytes);
        return false;
    }
    std::error_code ec;
    fs::create_directories(root_, ec);
    fs::path temp = file;
    temp += ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.close();
        if (!out) {
            AE_LOG_WARN("Save", "cannot write {}", paths::to_utf8(temp));
            fs::remove(temp, ec);
            return false;
        }
    }
    // Synced folders (OneDrive) and virus scanners can hold the old file for a moment.
    for (int attempt = 0; attempt < 5; ++attempt) {
        fs::rename(temp, file, ec);
        if (!ec) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    AE_LOG_WARN("Save", "cannot replace {}: {}", paths::to_utf8(file), ec.message());
    fs::remove(temp, ec);
    return false;
}

namespace {

// Deepest [ / { nesting outside strings (guards the recursive users of a parsed file).
u32 nesting_of(const std::string& text) {
    u32  depth = 0, deepest = 0;
    bool in_string = false;
    for (usize i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (in_string) {
            if (c == '\\') {
                ++i;
            } else if (c == '"') {
                in_string = false;
            }
        } else if (c == '"') {
            in_string = true;
        } else if (c == '[' || c == '{') {
            deepest = std::max(deepest, ++depth);
        } else if ((c == ']' || c == '}') && depth > 0) {
            --depth;
        }
    }
    return deepest;
}

} // namespace

bool SaveStore::read(std::string_view slot) {
    const fs::path  file = file_of(slot);
    std::error_code ec;
    if (file.empty() || !fs::is_regular_file(file, ec)) {
        return false; // nothing saved yet: not worth a warning
    }
    const auto size = fs::file_size(file, ec);
    if (ec || size > kMaxSaveBytes) {
        AE_LOG_WARN("Save", "{}: unreadable or too large", paths::to_utf8(file));
        return false;
    }
    std::ifstream in(file, std::ios::binary);
    std::string   text(static_cast<usize>(size), '\0');
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    if (!in || nesting_of(text) > kMaxSaveDepth + 2) {
        AE_LOG_WARN("Save", "{}: unreadable or corrupt", paths::to_utf8(file));
        return false;
    }
    nlohmann::json doc = nlohmann::json::parse(text, nullptr, false);
    if (!doc.is_object() || !doc.contains("format") || doc["format"] != "aether.save" || !doc.contains("version") ||
        !doc["version"].is_number_unsigned() || !doc.contains("data") || !doc["data"].is_object()) {
        AE_LOG_WARN("Save", "{}: corrupt or not a save file", paths::to_utf8(file));
        return false;
    }
    if (doc["version"].get<u64>() > kSaveVersion) {
        AE_LOG_WARN("Save", "{}: written by a newer version", paths::to_utf8(file));
        return false;
    }
    data_ = std::move(doc["data"]);
    return true;
}

bool SaveStore::erase_slot(std::string_view slot) {
    const fs::path  file = file_of(slot);
    std::error_code ec;
    return !file.empty() && fs::remove(file, ec);
}

std::vector<std::string> SaveStore::slots() const {
    std::vector<std::string> out;
    std::error_code          ec;
    for (fs::directory_iterator it(root_, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() == ".json") {
            const std::string name = paths::to_utf8(it->path().stem());
            if (sanitize_save_name(name) == name) {
                out.push_back(name);
            }
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace aether::gameplay
