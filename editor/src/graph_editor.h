// graph_editor.h — PRIVATE: the visual script (node graph) editor window (ADR-0018).
//
// Edits one .aegraph file at a time: a pannable / zoomable canvas (dragging empty space or
// right-dragging pans, the wheel zooms in fixed steps,
// right-click or dropping a wire on empty space opens the node menu), drag-to-wire between pins
// (type-checked; grabbing a connected data input picks its wire up, Alt+click clears a pin),
// comment boxes (drag the title to move what is inside, double-click it to rename), reroute dots
// (double-click a wire), Shift+drag box selection, copy / cut / paste as JSON text (also between
// graphs), F to fit the view, inline literals for unconnected inputs, a variables list (the
// script's properties), a searchable node palette, glowing exec wires while the game plays,
// live compile errors (the failing nodes are outlined red) and the generated Lua. Undo /
// redo keep whole-graph snapshots. Saving writes the file; the ScriptVM hot reloads it like Lua.
// Main thread only; draw() must run inside an ImGui frame.
#pragma once

#include "aether/core/math.h"
#include "aether/core/types.h"
#include "aether/scripting/visual_script.h"

#include <filesystem>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace aether::editor {

class GraphEditor {
public:
    // Opens `file` (absolute). `display` names it in the title (e.g. "scripts/door.aegraph").
    bool open(const std::filesystem::path& file, std::string display);
    // Creates `file` with the starter graph (fails if it exists) and opens it.
    bool create(const std::filesystem::path& file, std::string display);
    bool save();
    void close();

    // The editor window. `p_open` is the View-menu flag. `dock_id` (the Viewport's dock node, 0 =
    // none) receives the window as a tab the first time it is drawn in a session.
    void draw(bool* p_open, unsigned int dock_id = 0);

    [[nodiscard]] bool                         is_open() const noexcept { return !file_.empty(); }
    [[nodiscard]] bool                         dirty() const noexcept { return dirty_; }
    [[nodiscard]] const std::filesystem::path& file() const noexcept { return file_; }
    [[nodiscard]] scripting::VisualGraph&      graph() noexcept { return graph_; }
    [[nodiscard]] const scripting::GraphCompileResult& compiled();

    // Editing entry points shared by the UI and the self-test (each is one undo step).
    u32  add_node(std::string_view type, Vec2 canvas_pos);
    bool connect(u32 from, std::string_view from_pin, u32 to, std::string_view to_pin);
    void delete_selection();
    bool undo();
    bool redo();

    // Selection (node ids and comment ids are separate spaces).
    void select(std::set<u32> nodes, std::set<u32> comments = {});
    [[nodiscard]] const std::set<u32>& selection() const noexcept { return selection_; }
    [[nodiscard]] const std::set<u32>& comment_selection() const noexcept { return comment_selection_; }
    // Selects the nodes touching, and the comments inside, the canvas rectangle a-b.
    void box_select(Vec2 a, Vec2 b, bool additive);

    // Clipboard: the selected nodes / comments, the wires between them and the variables they use,
    // as graph JSON ("" with nothing selected). paste() puts the top-left corner at `canvas_pos`,
    // selects the copies and adds missing variables; false (no change) for other text.
    [[nodiscard]] std::string copy_selection() const;
    std::string               cut_selection();
    bool                      paste(std::string_view json, Vec2 canvas_pos);
    void                      duplicate_selection();

    u32  add_comment(Vec2 canvas_pos, Vec2 size, std::string title);
    u32  comment_around_selection(); // 0 without selected nodes
    // Moves the selection; comments take the nodes and comments inside them along.
    void move_selection(Vec2 delta);
    // Splits link number `link` with a reroute node at `canvas_pos`; returns its id.
    u32  insert_reroute(usize link, Vec2 canvas_pos);

    // Frames the selection, or the whole graph without one.
    void               fit_to_view();
    [[nodiscard]] Vec2 view_offset() const noexcept { return scroll_; }
    [[nodiscard]] f32  view_zoom() const noexcept { return zoom_; }

    // Exec wires to light up: (graph_trace_key, time it last ran) and the current time on the same
    // clock. Empty = nothing glows.
    void set_live_trace(const std::vector<std::pair<u64, f64>>& wires, f64 now);
    [[nodiscard]] bool has_focus() const noexcept { return focused_; }

private:
    struct PinRef {
        u32         node = 0;
        std::string pin;
        bool        output = false;
        explicit    operator bool() const noexcept { return node != 0; }
    };

    void expand_move_set(std::set<u32>& nodes, std::set<u32>& comments) const;
    void apply_move(const std::set<u32>& nodes, const std::set<u32>& comments, Vec2 delta);
    void draw_comments(const Vec2& origin);
    [[nodiscard]] scripting::GraphComment* find_comment(u32 id);
    [[nodiscard]] u32   comment_at(const Vec2& screen, const Vec2& origin, bool* resize_handle) const;
    [[nodiscard]] usize link_at(const Vec2& screen, const Vec2& origin) const; // links.size() = none
    void add_from_palette(std::string_view type);
    void snapshot(); // push the current graph onto the undo stack (before a change)
    void changed();  // after a change: dirty + recompile
    void draw_sidebar();
    void draw_canvas();
    void draw_status();
    void draw_node(u32 id, const Vec2& origin);
    void draw_create_menu();
    [[nodiscard]] Vec2   node_size(const scripting::GraphNode& n) const;
    [[nodiscard]] Vec2   pin_position(const scripting::GraphNode& n, std::string_view pin, bool output, const Vec2& origin) const;
    [[nodiscard]] PinRef pin_at(const Vec2& screen, const Vec2& origin) const;
    [[nodiscard]] u32    node_at(const Vec2& screen, const Vec2& origin) const;
    [[nodiscard]] Vec2   to_screen(const Vec2& canvas, const Vec2& origin) const { return origin + (canvas + scroll_) * zoom_; }
    [[nodiscard]] Vec2   to_canvas(const Vec2& screen, const Vec2& origin) const { return (screen - origin) / zoom_ - scroll_; }

    std::filesystem::path           file_;
    std::string                     display_;
    scripting::VisualGraph          graph_;
    scripting::GraphCompileResult   compiled_;
    bool                            compile_stale_ = true;
    bool                            dirty_ = false;
    std::vector<std::string>        undo_;
    std::vector<std::string>        redo_;
    std::set<u32>                   selection_;
    std::set<u32>                   comment_selection_;
    std::set<u32>                   move_nodes_; // what the current drag moves
    std::set<u32>                   move_comments_;
    u32                             resizing_ = 0;       // comment being resized
    u32                             renaming_ = 0;       // comment whose title is being typed
    bool                            rename_focus_ = false;
    bool                            boxing_ = false;     // Shift+drag
    Vec2                            box_start_{ 0.0f };  // canvas
    Vec2                            canvas_size_{ 0.0f };
    bool                            fit_pending_ = false;
    bool                            focused_ = false;
    std::unordered_map<u64, f64>    live_;
    f64                             live_now_ = 0.0;
    char                            palette_search_[64] = {};
    bool                            paste_requested_ = false;
    Vec2                            scroll_{ 40.0f, 40.0f };
    f32                             zoom_ = 1.0f;
    // Interaction state.
    PinRef                          drag_;            // wire being dragged
    bool                            moving_ = false;  // dragging selected nodes
    bool                            panning_ = false;      // right / middle drag
    bool                            panning_left_ = false; // left drag on empty canvas
    Vec2                            menu_canvas_pos_{ 0.0f };
    PinRef                          menu_connect_;    // wire dropped on empty space -> auto-connect
    bool                            open_menu_ = false;
    char                            search_[64] = {};
    bool                            show_lua_ = false;
    u32                             focus_node_ = 0; // scroll to this node next frame
    bool                            docked_once_ = false;
};

} // namespace aether::editor
