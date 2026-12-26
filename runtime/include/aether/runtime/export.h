// aether/runtime/export.h — "Export Game": turn a project into a folder another PC can run by
// double-clicking <GameName>.exe (roadmap 4.1). Works from an INSTALLED, read-only Aether: no
// compiler and no source tree are involved.
//
//   <out>/<GameName>[.exe]     the shipped aether-player, renamed (+ the DLLs next to it)
//   <out>/game.aeproject       cooked-only manifest (title, window, start scene)
//   <out>/shaders/**           GLSL + the baked spirv/ cache
//   <out>/content/**           scenes, scripts, graphs, sounds, data
//   <out>/assets/**            cooked assets
//   <out>/licenses/**          third-party license texts
//   <out>/aether-export.json   marker: lists every file the export wrote
//
// Safety: a non-empty folder is only replaced when the marker proves an earlier export made it,
// and even then only the files listed in the marker are removed; anything else in the folder is
// carried over. The export is assembled in a sibling staging folder and swapped in at the end, so
// a cancelled or failed export leaves the previous one intact.
//
// Thread-affinity: any thread, one export at a time (cooking uses the JobSystem when it is
// initialised, so do not call export_game from inside a job).
#pragma once

#include "aether/core/error.h"
#include "aether/core/types.h"
#include "aether/runtime/project.h"

#include <atomic>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace aether::runtime {

inline constexpr const char* kExportMarker  = "aether-export.json";
inline constexpr const char* kExportsFolder = "Aether Exports";

// A file name (without extension) for the game, valid on Windows: forbidden characters and
// control characters are dropped, leading/trailing spaces and dots trimmed, reserved device
// names (CON, NUL, COM1...) get a trailing '_', at most 64 bytes (cut on a UTF-8 boundary).
// Never empty ("Game"). Non-ASCII text is kept.
[[nodiscard]] std::string sanitize_game_name(std::string_view utf8_name);

// <documents_dir()>/Aether Exports/<sanitize_game_name(name)>
[[nodiscard]] std::filesystem::path default_export_dir(std::string_view game_name);

enum class ExportDirState : u8 {
    Missing = 0,
    Empty,
    PreviousExport, // holds a valid marker
    Foreign,        // anything else (also: a file, a link): never touched
};
[[nodiscard]] ExportDirState inspect_export_dir(const std::filesystem::path& dir);

// Ok when `out` may receive an export: not Foreign, not inside (or around) the project content,
// not inside the engine install.
[[nodiscard]] Result<void> validate_export_target(const std::filesystem::path& out,
                                                  const std::filesystem::path& content_root,
                                                  const std::filesystem::path& engine_root);

struct ExportIssue {
    std::string file;    // content-relative
    std::string message;
};

// Compiles (without running) every .lua and .aegraph below `content_root`.
[[nodiscard]] std::vector<ExportIssue> check_scripts(const std::filesystem::path& content_root);

// Every .aescene below `content_root`, content-relative with '/', sorted (UTF-8).
[[nodiscard]] std::vector<std::string> list_scenes(const std::filesystem::path& content_root);

struct ExportSettings {
    ProjectDesc           project;     // content_root, window, simulation...; startup_scene is used
    std::string           game_name;   // UTF-8; sanitised for the file name
    std::filesystem::path output_dir;  // absolute
    std::filesystem::path player_exe;  // the shipped aether-player(.exe)
    std::filesystem::path engine_root; // shaders/, resources/, licenses/
    bool                  zip = false; // also write <out>.zip
};

// Shared between the exporting thread and its observer.
struct ExportControl {
    std::atomic<bool> cancel{ false };
    std::atomic<u32>  done{ 0 };
    std::atomic<u32>  total{ 0 };

    void set_stage(std::string s) {
        std::lock_guard lock(mutex_);
        stage_ = std::move(s);
    }
    [[nodiscard]] std::string stage() const {
        std::lock_guard lock(mutex_);
        return stage_;
    }

private:
    mutable std::mutex mutex_;
    std::string        stage_;
};

struct ExportReport {
    std::filesystem::path    output_dir;
    std::filesystem::path    executable;
    std::filesystem::path    zip; // empty when none was written
    u32                      files = 0;
    u64                      bytes = 0;
    u64                      zip_bytes = 0;
    std::vector<ExportIssue> issues;   // scripts / graphs that do not compile, missing assets
    std::vector<std::string> warnings; // everything else worth telling the user
    bool                     cancelled = false;
};

// A cancelled export returns a report with `cancelled` set and leaves the target untouched.
[[nodiscard]] Result<ExportReport> export_game(const ExportSettings& settings, ExportControl* control = nullptr);

// ---- zip ----------------------------------------------------------------------------------------

// Zips the files (paths relative to `root`) under a top-level folder `top`. No zip64: fails for
// more than 65535 files or 4 GiB. UTF-8 names; files marked executable keep that bit on Unix.
[[nodiscard]] Result<void> write_zip(const std::filesystem::path& zip, const std::filesystem::path& root,
                                     const std::vector<std::filesystem::path>& files, std::string_view top,
                                     const std::atomic<bool>* cancel = nullptr);

// ---- desktop ------------------------------------------------------------------------------------

// Shows `dir` in the file manager (Explorer; xdg-open elsewhere).
[[nodiscard]] Result<void> open_folder(const std::filesystem::path& dir);

// Opens a text document in whatever the system uses for it (Notepad on Windows if nothing does).
[[nodiscard]] Result<void> open_document(const std::filesystem::path& file);

// A blocking error dialog on Windows; stderr elsewhere. For a game started by double-click.
void show_fatal_error(std::string_view title, std::string_view message);

} // namespace aether::runtime
