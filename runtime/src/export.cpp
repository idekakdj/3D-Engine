// export.cpp — "Export Game" (see aether/runtime/export.h).
#include "aether/runtime/export.h"

#include "aether/assets/asset_database.h"
#include "aether/assets/importers.h"
#include "aether/core/log.h"
#include "aether/core/paths_ext.h"
#include "aether/gameplay/procedural_mesh.h"
#include "aether/runtime/workspace.h"
#include "aether/scripting/visual_script.h"

#include <lua.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <format>
#include <fstream>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <thread>

#ifdef _WIN32
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    ifndef NOMINMAX
#        define NOMINMAX
#    endif
#    include <windows.h>
#    include <shellapi.h>
#endif

namespace fs = std::filesystem;
using json   = nlohmann::json;

namespace aether::runtime {
namespace {

std::string utf8(const fs::path& p) {
    const std::u8string s = p.generic_u8string();
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

fs::path from_utf8(std::string_view s) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string read_text(const fs::path& file, bool& ok) {
    std::ifstream in(file, std::ios::binary);
    ok = static_cast<bool>(in);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

// Regular files below `root` (content-relative), hidden folders and `skip` left out, sorted.
std::vector<fs::path> walk(const fs::path& root, const fs::path& skip = {}) {
    std::vector<fs::path> out;
    std::error_code       ec;
    for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        std::error_code   ec2;
        const std::string name = utf8(it->path().filename());
        if (it->is_directory(ec2)) {
            if ((!name.empty() && name[0] == '.') || (!skip.empty() && fs::equivalent(it->path(), skip, ec2))) {
                it.disable_recursion_pending();
            }
            continue;
        }
        if (it->is_regular_file(ec2)) {
            out.push_back(it->path().lexically_relative(root));
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

// True when `inner` is `outer` or lies below it (compared by file identity: case, links).
bool is_within(const fs::path& inner, const fs::path& outer) {
    std::error_code ec;
    if (outer.empty() || !fs::exists(outer, ec)) {
        return false;
    }
    for (fs::path p = fs::weakly_canonical(inner, ec); !p.empty(); p = p.parent_path()) {
        std::error_code ec2;
        if (fs::equivalent(p, outer, ec2)) {
            return true;
        }
        if (p == p.parent_path()) {
            break;
        }
    }
    return false;
}

struct Marker {
    std::vector<fs::path> files; // relative to the export folder
    std::string           zip;   // file name next to the folder
};

// nullopt unless `dir` holds a well-formed marker. Paths that would leave the folder are
// rejected, so a damaged marker can never make us delete elsewhere.
std::optional<Marker> read_marker(const fs::path& dir) {
    std::error_code ec;
    if (!fs::is_regular_file(fs::symlink_status(dir / kExportMarker, ec))) {
        return std::nullopt;
    }
    bool              ok   = false;
    const std::string text = read_text(dir / kExportMarker, ok);
    const json        j    = json::parse(text, nullptr, false);
    if (!ok || !j.is_object() || !j.contains("format") || j["format"] != "aether.export" || !j.contains("files") ||
        !j["files"].is_array()) {
        return std::nullopt;
    }
    Marker m;
    if (j.contains("zip") && j["zip"].is_string()) {
        m.zip = j["zip"].get<std::string>();
    }
    for (const json& f : j["files"]) {
        if (!f.is_string()) {
            return std::nullopt;
        }
        const fs::path p = from_utf8(f.get<std::string>()).lexically_normal();
        if (p.empty() || p.has_root_path() || *p.begin() == "..") {
            return std::nullopt;
        }
        m.files.push_back(p);
    }
    return m;
}

Result<void> copy_file_to(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    fs::create_directories(to.parent_path(), ec);
    if (!ec) {
        fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
    }
    if (ec) {
        return Error{ ErrorCode::IoError, std::format("cannot copy {} -> {}: {}", utf8(from), utf8(to), ec.message()) };
    }
    // An installed Aether may be read-only; the copy must stay replaceable by the next export.
    fs::permissions(to, fs::perms::owner_write | fs::perms::owner_read, fs::perm_options::add, ec);
    return {};
}

Result<void> write_text(const fs::path& file, const std::string& text) {
    std::ofstream f(file, std::ios::binary | std::ios::trunc);
    f << text;
    f.close();
    if (!f) {
        return Error{ ErrorCode::IoError, std::format("cannot write {}", utf8(file)) };
    }
    return {};
}

// Removes the (now) empty directories below and including `dir`.
void prune_empty_dirs(const fs::path& dir) {
    std::error_code ec;
    for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        std::error_code ec2;
        if (fs::is_directory(it->symlink_status(ec2))) {
            prune_empty_dirs(it->path());
        }
    }
    if (fs::is_empty(dir, ec)) {
        fs::remove(dir, ec);
    }
}

// Moves what a user added to an earlier export from `from` into `to`. False if something stayed.
bool carry_over(const fs::path& from, const fs::path& to) {
    bool            all = true;
    std::error_code ec;
    std::vector<fs::path> entries;
    for (auto it = fs::directory_iterator(from, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        entries.push_back(it->path());
    }
    for (const fs::path& e : entries) {
        const fs::path  dst = to / e.filename();
        std::error_code ec2;
        if (!fs::exists(fs::symlink_status(dst, ec2))) {
            fs::rename(e, dst, ec2);
            all = all && !ec2;
        } else if (fs::is_directory(fs::symlink_status(e, ec2)) && fs::is_directory(fs::symlink_status(dst, ec2))) {
            all = carry_over(e, dst) && all;
        } else {
            all = false;
        }
    }
    return all;
}

// A folder of freshly written files can be held for a moment (antivirus, indexer on Windows).
std::error_code rename_retry(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    for (int attempt = 0; attempt < 10; ++attempt) {
        fs::rename(from, to, ec);
        if (!ec) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return ec;
}

// ---- checks -------------------------------------------------------------------------------------

std::string lua_syntax_error(const std::string& source, const std::string& chunk) {
    const std::unique_ptr<lua_State, void (*)(lua_State*)> L(luaL_newstate(), &lua_close);
    if (!L) {
        return "out of memory";
    }
    if (luaL_loadbufferx(L.get(), source.data(), source.size(), ("@" + chunk).c_str(), "t") != LUA_OK) {
        const char* msg = lua_tostring(L.get(), -1);
        return msg != nullptr ? msg : "syntax error";
    }
    return {};
}

// Calls fn(key, string value) for every string member in the document.
template <class Fn>
void visit_strings(const json& j, const Fn& fn) {
    if (j.is_object()) {
        for (auto it = j.begin(); it != j.end(); ++it) {
            if (it->is_string()) {
                fn(it.key(), it->template get<std::string>());
            } else {
                visit_strings(*it, fn);
            }
        }
    } else if (j.is_array()) {
        for (const json& e : j) {
            visit_strings(e, fn);
        }
    }
}

// Scripts, sounds, meshes and materials named by scenes and prefabs that the export lacks.
void check_references(const fs::path& content, const assets::AssetDatabase& db, std::vector<ExportIssue>& issues) {
    std::set<std::string> known; // asset ids
    for (const assets::AssetRecord& r : db.all_assets()) {
        known.insert(r.id.to_string());
    }
    for (u32 i = 0; i < static_cast<u32>(gameplay::BuiltinMesh::Count); ++i) {
        known.insert(gameplay::builtin_mesh_id(static_cast<gameplay::BuiltinMesh>(i)).to_string());
    }
    for (u32 i = 0; i < static_cast<u32>(gameplay::BuiltinMaterial::Count); ++i) {
        known.insert(gameplay::builtin_material_id(static_cast<gameplay::BuiltinMaterial>(i)).to_string());
    }
    // Editor material instances live in the scene itself (ids tagged "AE3D MATI").
    const std::string instance_prefix = AssetId{ 0xAE3D4D4154490000ull, 0 }.to_string().substr(0, 12);

    for (const fs::path& rel : walk(content)) {
        const std::string ext = lower(utf8(rel.extension()));
        if (ext != ".aescene" && ext != ".aeprefab") {
            continue;
        }
        bool              ok   = false;
        const std::string text = read_text(content / rel, ok);
        const json        doc  = json::parse(text, nullptr, false, true);
        if (!ok || doc.is_discarded()) {
            issues.push_back({ utf8(rel), "is not readable JSON" });
            continue;
        }
        std::set<std::string> missing;
        visit_strings(doc, [&](const std::string& key, const std::string& value) {
            std::error_code ec;
            if (value.empty()) {
                return;
            }
            if (key == "script") {
                fs::path          script = from_utf8(value);
                const std::string e      = utf8(script.extension());
                if (e != ".lua" && e != ".aegraph") {
                    script += ".lua";
                }
                if (!fs::is_regular_file(content / "scripts" / script, ec)) {
                    missing.insert("missing script scripts/" + utf8(script));
                }
            } else if (key == "clip") {
                if (!fs::is_regular_file(content / from_utf8(value), ec)) {
                    missing.insert("missing sound " + value);
                }
            } else if ((key == "mesh" || key == "material") && value.size() == 32 && !value.starts_with(instance_prefix) &&
                       value.find_first_not_of('0') != std::string::npos && !known.contains(value)) {
                missing.insert("missing " + key + " asset " + value);
            }
        });
        for (const std::string& m : missing) {
            issues.push_back({ utf8(rel), m });
        }
    }
}

struct CopyJob {
    fs::path from;
    fs::path to; // relative to the export folder
};

} // namespace

// =================================================================================================
// names and targets
// =================================================================================================
std::string sanitize_game_name(std::string_view name) {
    std::string out;
    for (const char ch : name) {
        const auto c = static_cast<unsigned char>(ch);
        if (c >= 32 && c != 127 && std::string_view("<>:\"/\\|?*").find(ch) == std::string_view::npos) {
            out.push_back(ch);
        }
    }
    auto trim = [](std::string& s) {
        while (!s.empty() && (s.back() == ' ' || s.back() == '.')) {
            s.pop_back();
        }
        s.erase(0, std::min(s.find_first_not_of(" ."), s.size()));
    };
    trim(out);
    if (out.size() > 64) {
        usize cut = 64;
        while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) {
            --cut; // never split a UTF-8 sequence
        }
        out.resize(cut);
        trim(out);
    }
    if (out.empty()) {
        return "Game";
    }
    // Windows reserves device names with any extension ("con.txt").
    std::string stem = lower(out.substr(0, out.find('.')));
    while (!stem.empty() && stem.back() == ' ') {
        stem.pop_back();
    }
    const bool numbered = stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) && stem[3] >= '0' &&
                          stem[3] <= '9';
    if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul" || numbered) {
        out.insert(std::min(out.find('.'), out.size()), "_");
    }
    return out;
}

fs::path default_export_dir(std::string_view game_name) {
    return documents_dir() / kExportsFolder / from_utf8(sanitize_game_name(game_name));
}

ExportDirState inspect_export_dir(const fs::path& dir) {
    std::error_code ec;
    const auto      st = fs::symlink_status(dir, ec);
    if (st.type() == fs::file_type::not_found) {
        return ExportDirState::Missing;
    }
    if (!fs::is_directory(st)) {
        return ExportDirState::Foreign; // a file or a link (or unreadable)
    }
    const bool empty = fs::is_empty(dir, ec);
    if (ec) {
        return ExportDirState::Foreign;
    }
    if (empty) {
        return ExportDirState::Empty;
    }
    return read_marker(dir) ? ExportDirState::PreviousExport : ExportDirState::Foreign;
}

Result<void> validate_export_target(const fs::path& out, const fs::path& content_root, const fs::path& engine_root) {
    auto refuse = [&](std::string why) {
        return Result<void>(Error{ ErrorCode::InvalidArgument, std::move(why) });
    };
    if (out.empty() || !out.is_absolute() || out.lexically_normal() == out.root_path()) {
        return refuse("choose a full folder path for the export");
    }
    if (inspect_export_dir(out) == ExportDirState::Foreign) {
        return refuse(std::format("{} already exists and was not made by Export Game; nothing was changed. Choose an "
                                  "empty or new folder.",
                                  utf8(out)));
    }
    std::error_code ec;
    if (is_within(out, content_root) || is_within(content_root, out)) {
        return refuse("the output folder must not be inside (or contain) the project's content folder");
    }
    if (is_within(engine_root, out) || (is_installed_layout(engine_root) && is_within(out, engine_root))) {
        return refuse("the output folder must be outside the Aether installation");
    }
    return {};
}

// =================================================================================================
// checks
// =================================================================================================
std::vector<std::string> list_scenes(const fs::path& content_root) {
    std::vector<std::string> out;
    for (const fs::path& rel : walk(content_root)) {
        if (lower(utf8(rel.extension())) == ".aescene") {
            out.push_back(utf8(rel));
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<ExportIssue> check_scripts(const fs::path& content_root) {
    std::vector<ExportIssue> issues;
    for (const fs::path& rel : walk(content_root)) {
        const std::string ext = lower(utf8(rel.extension()));
        if (ext != ".lua" && ext != ".aegraph") {
            continue;
        }
        const std::string name = utf8(rel);
        bool              ok   = false;
        std::string       text = read_text(content_root / rel, ok);
        if (!ok) {
            issues.push_back({ name, "cannot be read" });
            continue;
        }
        if (ext == ".aegraph") {
            auto graph = scripting::graph_from_json(text);
            if (!graph) {
                issues.push_back({ name, graph.error().message });
                continue;
            }
            scripting::GraphCompileResult compiled = scripting::compile_graph_to_lua(*graph, name);
            if (!compiled.ok()) {
                for (const scripting::GraphError& e : compiled.errors) {
                    const scripting::GraphNode* n = graph->find(e.node);
                    const scripting::NodeDef*   d = n != nullptr ? scripting::find_node_def(n->type) : nullptr;
                    issues.push_back({ name, d != nullptr ? std::format("node {} ({}): {}", e.node, d->title, e.message)
                                                          : e.message });
                }
                continue;
            }
            text = std::move(compiled.lua);
        }
        if (std::string err = lua_syntax_error(text, name); !err.empty()) {
            if (err.starts_with(name + ":")) {
                err = "line " + err.substr(name.size() + 1); // the list already names the file
            }
            issues.push_back({ name, std::move(err) });
        }
    }
    return issues;
}

// =================================================================================================
// export
// =================================================================================================
Result<ExportReport> export_game(const ExportSettings& s, ExportControl* control) {
    ExportControl local;
    ExportControl& ctl = control != nullptr ? *control : local;
    ExportReport  report;
    std::error_code ec;

    const fs::path content = s.project.content_root;
    const fs::path out     = fs::absolute(s.output_dir, ec).lexically_normal();
    const fs::path target  = out.has_filename() ? out : out.parent_path(); // drop a trailing slash
    if (content.empty() || !fs::is_directory(content, ec)) {
        return Error{ ErrorCode::NotFound, std::format("content folder not found: {}", utf8(content)) };
    }
    if (s.project.startup_scene.empty() || !fs::is_regular_file(content / s.project.startup_scene, ec)) {
        return Error{ ErrorCode::NotFound,
                      std::format("start scene not found: {}", utf8(content / s.project.startup_scene)) };
    }
    // Only ever the player: never the editor, whatever the caller passes.
    if (lower(utf8(s.player_exe.stem())) != "aether-player" || !fs::is_regular_file(s.player_exe, ec)) {
        return Error{ ErrorCode::NotFound,
                      std::format("the game player is missing from this installation ({})", utf8(s.player_exe)) };
    }
    if (!fs::is_directory(s.engine_root / "shaders", ec)) {
        return Error{ ErrorCode::NotFound, std::format("shaders not found in {}", utf8(s.engine_root)) };
    }
    if (auto r = validate_export_target(target, content, s.engine_root); !r) {
        return r.error();
    }

    std::string name = sanitize_game_name(s.game_name);
    for (const char* taken : { "content", "assets", "shaders", "resources", "licenses", "game.aeproject", kExportMarker }) {
        if (s.player_exe.extension().empty() && lower(name) == taken) {
            name += "_game"; // without ".exe" the executable would collide with these
        }
    }
    fs::path exe_name = from_utf8(name);
    exe_name += s.player_exe.extension();

    // ---- what goes in ---------------------------------------------------------------------------
    ctl.set_stage("Collecting files");
    std::vector<CopyJob> jobs;
    jobs.push_back({ s.player_exe, exe_name });
    for (auto it = fs::directory_iterator(s.player_exe.parent_path(), ec); !ec && it != fs::directory_iterator();
         it.increment(ec)) {
        if (lower(utf8(it->path().extension())) == ".dll") {
            jobs.push_back({ it->path(), it->path().filename() });
        }
    }
    for (const fs::path& rel : walk(s.engine_root / "shaders")) {
        jobs.push_back({ s.engine_root / "shaders" / rel, fs::path("shaders") / rel });
    }
    if (fs::is_regular_file(s.engine_root / "resources" / "aether.png", ec)) { // window icon
        jobs.push_back({ s.engine_root / "resources" / "aether.png", fs::path("resources") / "aether.png" });
    }
    const std::vector<fs::path> licenses = walk(s.engine_root / "licenses");
    for (const fs::path& rel : licenses) {
        jobs.push_back({ s.engine_root / "licenses" / rel, fs::path("licenses") / rel });
    }
    bool notices = false;
    for (const fs::path& p : { s.engine_root / "THIRD_PARTY_NOTICES.md", s.engine_root / "docs" / "THIRD_PARTY_NOTICES.md" }) {
        if (!notices && fs::is_regular_file(p, ec)) {
            jobs.push_back({ p, fs::path("licenses") / "THIRD_PARTY_NOTICES.md" });
            notices = true;
        }
    }
    if (licenses.empty() || !notices) {
        report.warnings.push_back("third-party license texts were not found next to the engine (development build?)");
    }
    const fs::path              cooked_src = s.project.cooked_root;
    std::vector<fs::path>       sources;
    for (const fs::path& rel : walk(content, cooked_src)) {
        if (assets::is_supported_source(content / rel)) {
            sources.push_back(content / rel);
        }
        if (is_runtime_content_file(rel)) {
            jobs.push_back({ content / rel, fs::path("content") / rel });
        }
    }
    ctl.total = static_cast<u32>(jobs.size() + sources.size());

    ctl.set_stage("Checking scripts");
    report.issues = check_scripts(content);

    // ---- assemble in a staging folder next to the target ----------------------------------------
    const std::string tag = std::format("{:x}", static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count()));
    auto sibling = [&](const fs::path& suffix) {
        fs::path p = target;
        p += suffix;
        return p;
    };
    fs::create_directories(target.parent_path(), ec);
    const fs::path staging = sibling(from_utf8(".exporting-" + tag));
    if (!fs::create_directory(staging, ec) || ec) {
        return Error{ ErrorCode::IoError, std::format("cannot create a folder in {}: {}", utf8(target.parent_path()),
                                                      ec ? ec.message() : "it already exists") };
    }
    const fs::path zip         = sibling(".zip");
    const fs::path zip_partial = sibling(from_utf8(".zip.exporting-" + tag));
    // Removes our own temporary output on every early return.
    struct Cleanup {
        fs::path dir, file;
        ~Cleanup() {
            std::error_code e;
            if (!dir.empty()) fs::remove_all(dir, e);
            if (!file.empty()) fs::remove(file, e);
        }
    } cleanup{ staging, zip_partial };
    auto cancelled = [&]() {
        if (ctl.cancel.load()) {
            report.cancelled = true;
            return true;
        }
        return false;
    };

    ctl.set_stage("Cooking assets");
    {
        assets::AssetDatabase db;
        if (auto r = db.open(content, staging / "assets"); !r) {
            return r.error();
        }
        for (const fs::path& src : sources) {
            if (cancelled()) {
                return report;
            }
            const assets::ImportOutcome oc = db.import_source(src);
            if (oc.status == assets::ImportStatus::Failed) {
                report.issues.push_back({ oc.source_path, "failed to import: " + oc.error.message });
            }
            ++ctl.done;
        }
        if (auto r = db.save(); !r) {
            return r.error();
        }
        check_references(content, db, report.issues);
    }

    ctl.set_stage("Copying files");
    for (const CopyJob& job : jobs) {
        if (cancelled()) {
            return report;
        }
        if (auto r = copy_file_to(job.from, staging / job.to); !r) {
            return r.error();
        }
        ++ctl.done;
    }
    fs::permissions(staging / exe_name, fs::perms::owner_exec, fs::perm_options::add, ec);

    ProjectDesc project   = s.project;
    project.content_root  = staging / "content";
    project.cooked_root   = staging / "assets";
    project.cooked_assets = true;
    if (auto r = write_text(staging / "game.aeproject", project_to_json(project, staging)); !r) {
        return r.error();
    }

    // ---- marker -----------------------------------------------------------------------------------
    std::optional<Marker> previous = read_marker(target);
    bool                  make_zip = s.zip;
    if (make_zip && fs::exists(fs::symlink_status(zip, ec)) && !(previous && previous->zip == utf8(zip.filename()))) {
        make_zip = false;
        report.warnings.push_back(std::format("{} already exists and was not made by this export: no zip written",
                                              utf8(zip)));
    }
    std::vector<fs::path> files = walk(staging);
    files.emplace_back(kExportMarker);
    {
        json m;
        m["format"]  = "aether.export";
        m["version"] = 1;
        m["name"]    = name;
        if (make_zip) {
            m["zip"] = utf8(zip.filename());
        }
        m["files"] = json::array();
        for (const fs::path& f : files) {
            m["files"].push_back(utf8(f));
        }
        if (auto r = write_text(staging / kExportMarker, m.dump(1) + "\n"); !r) {
            return r.error();
        }
    }
    report.files = static_cast<u32>(files.size());
    for (const fs::path& f : files) {
        report.bytes += fs::file_size(staging / f, ec);
    }
    if (make_zip) {
        ctl.set_stage("Writing zip");
        if (auto r = write_zip(zip_partial, staging, files, name, &ctl.cancel); !r) {
            if (cancelled()) {
                return report;
            }
            report.warnings.push_back("no zip written: " + r.error().message);
            make_zip = false;
        }
    }
    if (cancelled()) {
        return report;
    }

    // ---- swap it in ------------------------------------------------------------------------------
    ctl.set_stage("Finishing");
    const ExportDirState state = inspect_export_dir(target); // again: things may have changed
    if (state == ExportDirState::Foreign) {
        return Error{ ErrorCode::AlreadyExists, std::format("{} changed during the export; nothing was replaced", utf8(target)) };
    }
    previous = read_marker(target);
    fs::path backup;
    if (state == ExportDirState::PreviousExport) {
        backup = sibling(from_utf8(".previous-" + tag));
        fs::rename(target, backup, ec);
        if (ec) {
            return Error{ ErrorCode::IoError, std::format("cannot replace {} (is the game still running?): {}",
                                                          utf8(target), ec.message()) };
        }
    } else if (state == ExportDirState::Empty) {
        fs::remove(target, ec);
    }
    ec = rename_retry(staging, target);
    if (ec) {
        const std::string why = ec.message();
        if (!backup.empty()) {
            fs::rename(backup, target, ec);
        }
        return Error{ ErrorCode::IoError, std::format("cannot create {}: {}", utf8(target), why) };
    }
    cleanup.dir.clear();
    if (!backup.empty() && previous) {
        for (const fs::path& f : previous->files) {
            // Only what the earlier export wrote, and never through a link a user put there.
            std::error_code e;
            bool            linked = false;
            for (fs::path p = f.parent_path(); !p.empty(); p = p.parent_path()) {
                linked = linked || fs::is_symlink(fs::symlink_status(backup / p, e));
            }
            if (!linked) {
                fs::remove(backup / f, e);
            }
        }
        prune_empty_dirs(backup);
        if (fs::exists(backup, ec)) {
            if (carry_over(backup, target)) {
                prune_empty_dirs(backup);
            } else {
                report.warnings.push_back(std::format("some files you added were kept in {}", utf8(backup)));
            }
        }
    }
    if (make_zip) {
        fs::remove(zip, ec);
        fs::rename(zip_partial, zip, ec);
        if (ec) {
            report.warnings.push_back(std::format("cannot write {}: {}", utf8(zip), ec.message()));
        } else {
            cleanup.file.clear();
            report.zip       = zip;
            report.zip_bytes = fs::file_size(zip, ec);
        }
    }
    report.output_dir = target;
    report.executable = target / exe_name;
    ctl.set_stage("Done");
    AE_LOG_INFO("Export", "exported '{}' to {} ({} files, {} bytes, {} issues)", name, utf8(target), report.files,
                report.bytes, report.issues.size());
    return report;
}

// =================================================================================================
// desktop
// =================================================================================================
Result<void> open_folder(const fs::path& dir) {
#ifdef _WIN32
    const auto rc = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
    if (rc <= 32) {
        return Error{ ErrorCode::IoError, std::format("cannot open {}", utf8(dir)) };
    }
    return {};
#else
    std::error_code ec;
    for (const char* tool : { "/usr/bin/xdg-open", "/usr/local/bin/xdg-open", "/usr/bin/open" }) {
        if (fs::exists(tool, ec)) {
            return launch_detached(tool, { utf8(dir) });
        }
    }
    return Error{ ErrorCode::Unsupported, std::format("no file manager found; the folder is {}", utf8(dir)) };
#endif
}

Result<void> open_document(const fs::path& file) {
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) {
        return Error{ ErrorCode::NotFound, std::format("{} is missing", utf8(file)) };
    }
#ifdef _WIN32
    auto rc = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", file.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
    if (rc <= 32) { // typically: no program is associated with .md
        const std::wstring quoted = L"\"" + file.wstring() + L"\"";
        rc = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", L"notepad.exe", quoted.c_str(), nullptr, SW_SHOWNORMAL));
    }
    if (rc <= 32) {
        return Error{ ErrorCode::IoError, std::format("cannot open {}", utf8(file)) };
    }
    return {};
#else
    return open_folder(file); // xdg-open takes files too
#endif
}

void show_fatal_error(std::string_view title, std::string_view message) {
    std::fprintf(stderr, "%.*s: %.*s\n", static_cast<int>(title.size()), title.data(),
                 static_cast<int>(message.size()), message.data());
#ifdef _WIN32
    auto wide = [](std::string_view s) {
        const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
        std::wstring w(static_cast<std::size_t>(std::max(n, 0)), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
        return w;
    };
    MessageBoxW(nullptr, wide(message).c_str(), wide(title).c_str(), MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
#endif
}

} // namespace aether::runtime
