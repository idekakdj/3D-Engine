// export_zip.cpp — the small zip writer behind "Export Game" (see aether/runtime/export.h).
// Deflate comes from stb_image_write (already a dependency); no zip64.
#include "aether/runtime/export.h"

#include "aether/core/paths_ext.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <format>
#include <fstream>

#ifdef _MSC_VER
#    pragma warning(disable : 4505) // unused static functions are reported at the end of the file
#    pragma warning(push, 0)
#    pragma warning(disable : 4996)
#elif defined(__GNUC__)
#    pragma GCC diagnostic push
#    pragma GCC diagnostic ignored "-Wunused-function"
#    pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#define STB_IMAGE_WRITE_STATIC // private copy: tests define their own implementation
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include <stb_image_write.h>
#ifdef _MSC_VER
#    pragma warning(pop)
#elif defined(__GNUC__)
#    pragma GCC diagnostic pop
#endif

namespace fs = std::filesystem;

namespace aether::runtime {
namespace {

u32 crc32(const std::vector<char>& data) {
    static const std::array<u32, 256> table = [] {
        std::array<u32, 256> t{};
        for (u32 i = 0; i < 256; ++i) {
            u32 c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1u) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            }
            t[i] = c;
        }
        return t;
    }();
    u32 c = 0xFFFFFFFFu;
    for (const char b : data) {
        c = table[(c ^ static_cast<unsigned char>(b)) & 0xFFu] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

void put16(std::string& s, u32 v) {
    s.push_back(static_cast<char>(v & 0xFFu));
    s.push_back(static_cast<char>((v >> 8) & 0xFFu));
}
void put32(std::string& s, u32 v) {
    put16(s, v & 0xFFFFu);
    put16(s, v >> 16);
}

} // namespace

Result<void> write_zip(const fs::path& zip, const fs::path& root, const std::vector<fs::path>& files,
                       std::string_view top, const std::atomic<bool>* cancel) {
    constexpr u64 kLimit = 0xFFFF0000ull;
    if (files.size() > 0xFFFF) {
        return Error{ ErrorCode::Unsupported, "too many files for a zip" };
    }
    std::ofstream out(zip, std::ios::binary | std::ios::trunc);
    if (!out) {
        return Error{ ErrorCode::IoError, std::format("cannot write {}", paths::to_utf8(zip)) };
    }
    const auto today = std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now());
    const std::chrono::year_month_day ymd{ today };
    const u32 dos_date = (static_cast<u32>(static_cast<int>(ymd.year()) - 1980) << 9) |
                         (static_cast<u32>(static_cast<unsigned>(ymd.month())) << 5) |
                         static_cast<u32>(static_cast<unsigned>(ymd.day()));

    std::string directory;
    u64         offset = 0;
    for (const fs::path& rel : files) {
        if (cancel != nullptr && cancel->load()) {
            return Error{ ErrorCode::Unknown, "cancelled" };
        }
        const fs::path  file = root / rel;
        std::error_code ec;
        const u64       size = fs::file_size(file, ec);
        if (ec || size > kLimit) {
            return Error{ ErrorCode::IoError, std::format("cannot zip {}", paths::to_utf8(file)) };
        }
        std::vector<char> data(static_cast<usize>(size));
        std::ifstream     in(file, std::ios::binary);
        if (!in || (size > 0 && !in.read(data.data(), static_cast<std::streamsize>(size)))) {
            return Error{ ErrorCode::IoError, std::format("cannot read {}", paths::to_utf8(file)) };
        }
        const u32 crc    = crc32(data);
        u32       method = 0; // stored
        u32       packed = static_cast<u32>(size);
        unsigned char* deflated = nullptr;
        if (size > 64 && size < (512u << 20)) {
            int len  = 0;
            deflated = stbi_zlib_compress(reinterpret_cast<unsigned char*>(data.data()), static_cast<int>(size), &len, 8);
            // zlib = 2 byte header + raw deflate + 4 byte Adler-32; zip wants the raw stream.
            if (deflated != nullptr && len > 6 && static_cast<u64>(len - 6) < size) {
                method = 8;
                packed = static_cast<u32>(len - 6);
            }
        }
        const fs::perms perms = fs::status(file, ec).permissions();
        const bool      exec  = (perms & fs::perms::owner_exec) != fs::perms::none;
        const u32       mode  = exec ? 0100755u : 0100644u;

        std::string name(top);
        name += '/';
        const std::u8string u8 = rel.generic_u8string();
        name.append(reinterpret_cast<const char*>(u8.data()), u8.size());

        std::string common; // version needed .. name length, shared by both headers
        put16(common, 20);
        put16(common, 0x0800); // UTF-8 names
        put16(common, method);
        put16(common, 0); // time
        put16(common, dos_date);
        put32(common, crc);
        put32(common, packed);
        put32(common, static_cast<u32>(size));
        put16(common, static_cast<u32>(name.size()));

        std::string local;
        put32(local, 0x04034b50u);
        local += common;
        put16(local, 0); // extra
        local += name;
        out.write(local.data(), static_cast<std::streamsize>(local.size()));
        if (method == 8) {
            out.write(reinterpret_cast<const char*>(deflated) + 2, static_cast<std::streamsize>(packed));
        } else {
            out.write(data.data(), static_cast<std::streamsize>(size));
        }
        std::free(deflated);

        put32(directory, 0x02014b50u);
        put16(directory, (3u << 8) | 20u); // made by: Unix (permission bits)
        directory += common;
        put16(directory, 0); // extra
        put16(directory, 0); // comment
        put16(directory, 0); // disk
        put16(directory, 0); // internal attributes
        put32(directory, mode << 16);
        put32(directory, static_cast<u32>(offset));
        directory += name;

        offset += local.size() + packed;
        if (offset > kLimit) {
            return Error{ ErrorCode::Unsupported, "the game is too large for a zip (over 4 GiB)" };
        }
    }
    std::string end;
    put32(end, 0x06054b50u);
    put16(end, 0);
    put16(end, 0);
    put16(end, static_cast<u32>(files.size()));
    put16(end, static_cast<u32>(files.size()));
    put32(end, static_cast<u32>(directory.size()));
    put32(end, static_cast<u32>(offset));
    put16(end, 0);
    out.write(directory.data(), static_cast<std::streamsize>(directory.size()));
    out.write(end.data(), static_cast<std::streamsize>(end.size()));
    out.close();
    if (!out) {
        return Error{ ErrorCode::IoError, std::format("cannot write {}", paths::to_utf8(zip)) };
    }
    return {};
}

} // namespace aether::runtime
