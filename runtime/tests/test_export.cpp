// test_export.cpp — "Export Game": names, target safety, file set, script checks, zip.
#include <doctest/doctest.h>

#include "aether/runtime/export.h"
#include "aether/runtime/workspace.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;
using namespace aether;
using namespace aether::runtime;

namespace {

struct TempDir {
    fs::path path;
    TempDir() {
        path = fs::temp_directory_path() /
               std::format("aether-export-test-{:x}", std::chrono::steady_clock::now().time_since_epoch().count());
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void write(const fs::path& file, const std::string& text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
}

std::string slurp(const fs::path& file) {
    std::ifstream     in(file, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

bool has_issue(const std::vector<ExportIssue>& issues, const std::string& file, const std::string& text) {
    return std::any_of(issues.begin(), issues.end(), [&](const ExportIssue& i) {
        return i.file == file && i.message.find(text) != std::string::npos;
    });
}

// A stand-in installation (engine root + player) and an empty project.
struct Fixture {
    TempDir        tmp;
    ExportSettings settings;
    Fixture() {
        const fs::path engine = tmp.path / "engine";
        write(engine / "shaders" / "renderer" / "a.frag", "void main() {}\n");
        write(engine / "shaders" / "spirv" / "0123.spv", "spv");
        write(engine / "resources" / "aether.png", "png");
        write(engine / "licenses" / "lua" / "LICENSE", "MIT");
        write(engine / "THIRD_PARTY_NOTICES.md", "notices");
        write(engine / "bin" / "aether-player", std::string(5000, 'p')); // compressible
        write(engine / "bin" / "runtime.dll", "dll");
        fs::permissions(engine / "bin" / "aether-player", fs::perms::owner_exec, fs::perm_options::add);

        auto manifest = create_project(tmp.path / "projects", "My Game", ProjectTemplate::Empty, {});
        REQUIRE(manifest.has_value());
        auto project = load_project(*manifest);
        REQUIRE(project.has_value());
        const fs::path content = project->content_root;
        write(content / "scripts" / "ok.lua", "function on_update(self, dt) end\n");
        write(content / "sounds" / "hop.wav", "RIFF");
        write(content / "notes.md", "not shipped");

        settings.project     = *project;
        settings.game_name   = "Zoë's Game: Part 2";
        settings.output_dir  = tmp.path / "out" / "game \xC3\xA9";
        settings.player_exe  = engine / "bin" / "aether-player";
        settings.engine_root = engine;
    }
};

} // namespace

TEST_CASE("export: game names become valid Windows file names") {
    CHECK(sanitize_game_name("Catch the Balls") == "Catch the Balls");
    CHECK(sanitize_game_name("a<b>c:d\"e/f\\g|h?i*j\n") == "abcdefghij");
    CHECK(sanitize_game_name("  ..hidden.. ") == "hidden");
    CHECK(sanitize_game_name("../../etc") == "etc"); // never a path
    CHECK(sanitize_game_name("") == "Game");
    CHECK(sanitize_game_name(" . . ") == "Game");
    for (const char* reserved : { "CON", "nul", "Aux", "PRN", "com1", "LPT9", "COM0" }) {
        CHECK(sanitize_game_name(reserved) == std::string(reserved) + "_");
    }
    CHECK(sanitize_game_name("con.txt") == "con_.txt");
    CHECK(sanitize_game_name("Console") == "Console");
    CHECK(sanitize_game_name("Zo\xC3\xAB \xE6\x97\xA5") == "Zo\xC3\xAB \xE6\x97\xA5");
    // Cut to 64 bytes without splitting a UTF-8 sequence.
    const std::string long_name = std::string(63, 'x') + "\xC3\xA9tail";
    CHECK(sanitize_game_name(long_name) == std::string(63, 'x'));
}

TEST_CASE("export: only a marker proves a folder may be replaced") {
    TempDir tmp;
    CHECK(inspect_export_dir(tmp.path / "none") == ExportDirState::Missing);
    fs::create_directories(tmp.path / "empty");
    CHECK(inspect_export_dir(tmp.path / "empty") == ExportDirState::Empty);
    write(tmp.path / "file", "x");
    CHECK(inspect_export_dir(tmp.path / "file") == ExportDirState::Foreign);
    write(tmp.path / "mine" / "thesis.docx", "x");
    CHECK(inspect_export_dir(tmp.path / "mine") == ExportDirState::Foreign);
    const fs::path marker = tmp.path / "mine" / kExportMarker;
    for (const char* bad : { "garbage", "{}", R"({"format":"aether.export"})",
                             R"({"format":"aether.export","files":["../x"]})",
                             R"({"format":"aether.export","files":["/etc/passwd"]})" }) {
        write(marker, bad);
        CHECK(inspect_export_dir(tmp.path / "mine") == ExportDirState::Foreign);
    }
    write(marker, R"({"format":"aether.export","files":["a"]})");
    CHECK(inspect_export_dir(tmp.path / "mine") == ExportDirState::PreviousExport);

    CHECK_FALSE(validate_export_target("relative/dir", tmp.path / "c", tmp.path / "e").has_value());
    fs::create_directories(tmp.path / "c");
    CHECK_FALSE(validate_export_target(tmp.path / "c" / "out", tmp.path / "c", tmp.path / "e").has_value());
    CHECK_FALSE(validate_export_target(tmp.path, tmp.path / "c", tmp.path / "e").has_value()); // foreign / around
    CHECK(validate_export_target(tmp.path / "new", tmp.path / "c", tmp.path / "e").has_value());
}

TEST_CASE("export: scripts and graphs that do not compile are reported") {
    TempDir tmp;
    write(tmp.path / "scripts" / "good.lua", "local x = 1\nfunction on_start(self) error('never run') end\n");
    write(tmp.path / "scripts" / "bad.lua", "function on_start(self)\n  x = = 1\nend\n");
    write(tmp.path / "scripts" / "broken.aegraph", "{ not json");
    write(tmp.path / "scripts" / "unknown.aegraph",
          R"({"format":"aether.graph","version":1,"nodes":[{"id":1,"type":"no.such.node"}],"links":[]})");
    const std::vector<ExportIssue> issues = check_scripts(tmp.path);
    CHECK(has_issue(issues, "scripts/bad.lua", "line 2:"));
    CHECK(has_issue(issues, "scripts/broken.aegraph", ""));
    CHECK(has_issue(issues, "scripts/unknown.aegraph", ""));
    CHECK_FALSE(has_issue(issues, "scripts/good.lua", ""));
}

TEST_CASE("export: file set, replace rules, cancel and zip") {
    Fixture f;
    ExportSettings& s = f.settings;
    const fs::path  content = s.project.content_root;
    s.zip = true;

    auto r = export_game(s);
    REQUIRE_MESSAGE(r.has_value(), (r ? std::string() : r.error().message));
    const fs::path out = s.output_dir;
    CHECK_FALSE(r->cancelled);
    CHECK(r->executable.filename() == fs::path(u8"Zoë's Game Part 2"));
    for (const char* rel : { "Zo\xC3\xAB's Game Part 2", "runtime.dll", "game.aeproject", "shaders/renderer/a.frag",
                             "shaders/spirv/0123.spv", "resources/aether.png", "licenses/lua/LICENSE",
                             "licenses/THIRD_PARTY_NOTICES.md", "content/scenes/main.aescene",
                             "content/scripts/ok.lua", "content/sounds/hop.wav", "assets/asset_db.json", kExportMarker }) {
        CHECK_MESSAGE(fs::is_regular_file(out / fs::path(std::u8string(reinterpret_cast<const char8_t*>(rel)))), rel);
    }
    CHECK_FALSE(fs::exists(out / "content" / "notes.md"));
    CHECK_FALSE(fs::exists(out / "aether-install.json"));
    CHECK(r->issues.empty()); // the builtin floor mesh / material are not "missing"
    CHECK(r->files == 13);
    CHECK(r->bytes > 5000);
    REQUIRE_FALSE(r->zip.empty());
    const std::string zip = slurp(r->zip);
    CHECK(zip.size() == r->zip_bytes);
    CHECK(zip.substr(0, 4) == "PK\x03\x04");
    CHECK(zip.size() < r->bytes + 3000); // the 5000 byte player deflates

    auto manifest = load_project(out / "game.aeproject");
    REQUIRE(manifest.has_value());
    CHECK(manifest->cooked_assets);
    CHECK(manifest->content_root == out / "content");
    CHECK(slurp(out / "game.aeproject").find("exporting") == std::string::npos); // no staging paths

    // Again over the previous export: stale files go, what the user added stays.
    write(out / "screenshots" / "mine.png", "keep");
    fs::remove(content / "sounds" / "hop.wav");
    write(content / "scripts" / "bad.lua", "function (");
    write(content / "scenes" / "broken.aescene",
          R"({"a":{"script":"nothing","clip":"sounds/gone.wav","mesh":"0123456789abcdef0123456789abcdef"}})");
    r = export_game(s);
    REQUIRE_MESSAGE(r.has_value(), (r ? std::string() : r.error().message));
    CHECK_FALSE(fs::exists(out / "content" / "sounds" / "hop.wav"));
    CHECK(slurp(out / "screenshots" / "mine.png") == "keep");
    CHECK(has_issue(r->issues, "scripts/bad.lua", ""));
    CHECK(has_issue(r->issues, "scenes/broken.aescene", "scripts/nothing.lua"));
    CHECK(has_issue(r->issues, "scenes/broken.aescene", "sounds/gone.wav"));
    CHECK(has_issue(r->issues, "scenes/broken.aescene", "mesh asset"));
    CHECK_FALSE(r->zip.empty()); // our own zip is replaced
    // Nothing temporary is left next to the export.
    CHECK(std::distance(fs::directory_iterator(out.parent_path()), fs::directory_iterator{}) == 2);

    // Cancel: the previous export stays exactly as it was.
    const std::string before = slurp(out / kExportMarker);
    ExportControl     control;
    control.cancel = true;
    r = export_game(s, &control);
    REQUIRE(r.has_value());
    CHECK(r->cancelled);
    CHECK(slurp(out / kExportMarker) == before);
    CHECK(std::distance(fs::directory_iterator(out.parent_path()), fs::directory_iterator{}) == 2);

    // A foreign folder is never touched.
    s.output_dir = f.tmp.path / "documents";
    write(s.output_dir / "important.txt", "important");
    r = export_game(s);
    CHECK_FALSE(r.has_value());
    CHECK(slurp(s.output_dir / "important.txt") == "important");
    CHECK(std::distance(fs::directory_iterator(s.output_dir), fs::directory_iterator{}) == 1);

    // A zip somebody else made is not overwritten.
    s.output_dir = f.tmp.path / "out2" / "game";
    write(f.tmp.path / "out2" / "game.zip", "theirs");
    r = export_game(s);
    REQUIRE(r.has_value());
    CHECK(r->zip.empty());
    CHECK(slurp(f.tmp.path / "out2" / "game.zip") == "theirs");

    // Never the editor.
    s.player_exe = s.engine_root / "bin" / "aether-editor";
    write(s.player_exe, "editor");
    CHECK_FALSE(export_game(s).has_value());
}
