// aether/core/crash.h — local crash reports for the editor and player (additive).
//
// After install(), an unhandled crash or std::terminate writes <dir>/<UTC time>/ with
//     report.txt     reason, application, engine version, GPU / driver
//     log.txt        the last log lines
//     minidump.dmp   (Windows)     backtrace.txt   (Linux)
// and, if asked to, shows a message box saying where that is. Nothing is ever sent anywhere.
#pragma once

#include "aether/core/types.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace aether::crash {

struct Options {
    std::filesystem::path directory;      // empty: default_directory()
    std::string           application;    // "Aether Editor", a game's name, ...
    bool                  dialog = false; // never set this for automated runs (is_automated())
};

// Installs the handlers and starts keeping log lines. Call once, early, on the main thread.
void install(const Options& options);
// Recorded in later reports. Thread-safe enough for a single writer at startup.
void set_gpu(std::string_view description);

[[nodiscard]] std::filesystem::path default_directory(); // <cache>/crashes
// True for command lines of unattended runs (--check, --frames, --self-test, --export,
// --package) and when env AETHER_NO_CRASH_DIALOG is set.
[[nodiscard]] bool is_automated(int argc, const char* const* argv);

// The newest report under `directory` that mark_seen() has not acknowledged.
[[nodiscard]] std::optional<std::filesystem::path> unseen_report(const std::filesystem::path& directory);
// Acknowledges every report under `directory`.
void mark_seen(const std::filesystem::path& directory);

// Test hook, called once per frame: env AETHER_CRASH_TEST = segv | abort | terminate crashes on
// the fifth call. Does nothing otherwise.
void test_hook();

} // namespace aether::crash
