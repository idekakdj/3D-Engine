// export_dialog.h — PRIVATE: File > Export Game... (roadmap 4.1).
//
// A modal dialog over runtime::export_game: form -> background thread with progress and Cancel ->
// result. The command line (--export) and the self-test drive the same object (set the public
// fields, call start()).
//
// Thread-affinity: main thread only (the export itself runs on the dialog's own thread).
#pragma once

#include "aether/runtime/export.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace aether::editor {

class EditorApp;

class ExportDialog {
public:
    enum class Stage : u8 { Closed = 0, Form, Running, Finished };

    ExportDialog() = default;
    ~ExportDialog(); // cancels and waits for a running export
    ExportDialog(const ExportDialog&)            = delete;
    ExportDialog& operator=(const ExportDialog&) = delete;

    // Stops Play, reads the project manifest and fills the form. No effect while exporting.
    void open(EditorApp& app);
    // Refills the form from a project (open() passes the editor's; the self-test its own).
    void set_project(runtime::ProjectDesc project, std::string current_scene = {});
    // Saves unsaved work, then exports the form's values on a thread. False (see error()) if not.
    bool start(EditorApp& app);
    void cancel();
    void close();
    // Once per frame inside the ImGui frame: collects a finished export and draws the modal.
    void draw(EditorApp& app);

    [[nodiscard]] Stage                 stage() const noexcept { return stage_; }
    [[nodiscard]] bool                  visible() const noexcept { return stage_ != Stage::Closed; }
    [[nodiscard]] const std::string&    error() const noexcept { return error_; }
    // Set once Finished (empty when the export failed: see error()).
    [[nodiscard]] const std::optional<runtime::ExportReport>& report() const noexcept { return report_; }

    // ---- the form ---------------------------------------------------------------------------------
    std::string name;   // UTF-8
    std::string scene;  // content-relative
    std::string title;
    int         width      = 1280;
    int         height     = 720;
    bool        fullscreen = false;
    std::string output;  // UTF-8; follows the name until edited
    bool        zip              = false;
    bool        open_when_done   = true;

    void set_name(const std::string& value); // updates the default title and output folder

private:
    void draw_form(EditorApp& app);
    void draw_result();
    void poll();

    Stage                                 stage_ = Stage::Closed;
    runtime::ProjectDesc                  project_;
    std::vector<std::string>              scenes_;
    std::vector<runtime::ExportIssue>     script_errors_;
    std::string                           default_output_;
    std::string                           error_;
    std::string                           note_;
    std::optional<runtime::ExportReport>  report_;

    // the export thread; result_ / failure_ are read only after it was joined (done_)
    std::thread                           thread_;
    std::unique_ptr<runtime::ExportControl> control_;
    std::atomic<bool>                     done_{ false };
    std::optional<runtime::ExportReport>  result_;
    std::string                           failure_;
};

} // namespace aether::editor
