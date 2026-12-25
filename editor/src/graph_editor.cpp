// graph_editor.cpp — the visual script editor window (see graph_editor.h, ADR-0018).
#include "graph_editor.h"

#include "aether/core/log.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <iterator>
#include <format>
#include <unordered_map>

namespace aether::editor {

using namespace aether::scripting;

namespace {
constexpr f32 kNodeWidth = 210.0f;
constexpr f32 kWideNodeWidth = 300.0f;
constexpr f32 kHeader = 24.0f;
constexpr f32 kRow = 24.0f;
constexpr f32 kPinRadius = 5.5f;
constexpr Vec2 kRerouteSize{ 44.0f, 22.0f };
constexpr f32 kResizeHandle = 16.0f;
constexpr f64 kGlowSeconds = 0.5;
// Fixed zoom steps: each distinct text size bakes new glyphs into the UI font atlas, so a handful
// of sizes keeps the atlas stable (continuous zoom rebuilt it on every wheel step). The two
// smallest are only reached by fit-to-view and zooming far out.
constexpr f32 kZoomSteps[] = { 0.25f, 0.375f, 0.5f, 0.625f, 0.75f, 0.875f, 1.0f, 1.125f, 1.25f, 1.5f };

// The choices of the UI nodes' 'anchor' input (scripting's ui.* anchor names).
constexpr const char* kAnchors[] = { "top_left", "top",         "top_right", "left",        "center",
                                     "right",    "bottom_left", "bottom",    "bottom_right" };

ImVec2 iv(const Vec2& v) { return ImVec2(v.x, v.y); }
Vec2   vv(const ImVec2& v) { return Vec2(v.x, v.y); }

ImU32 pin_color(PinType t) {
    switch (t) {
    case PinType::Exec: return IM_COL32(235, 235, 235, 255);
    case PinType::Bool: return IM_COL32(200, 60, 60, 255);
    case PinType::Number: return IM_COL32(120, 220, 120, 255);
    case PinType::Vector: return IM_COL32(240, 200, 60, 255);
    case PinType::String: return IM_COL32(230, 90, 200, 255);
    case PinType::Entity: return IM_COL32(80, 170, 250, 255);
    case PinType::Any: return IM_COL32(170, 170, 170, 255);
    }
    return IM_COL32_WHITE;
}

ImU32 header_color(std::string_view category) {
    if (category == "Events") return IM_COL32(150, 40, 40, 255);
    if (category == "Flow") return IM_COL32(90, 90, 100, 255);
    if (category == "Actions") return IM_COL32(40, 80, 150, 255);
    if (category == "Variables") return IM_COL32(40, 120, 90, 255);
    if (category == "Entity") return IM_COL32(40, 110, 140, 255);
    if (category == "Input") return IM_COL32(130, 80, 150, 255);
    if (category == "Physics") return IM_COL32(150, 95, 35, 255);
    if (category == "Audio") return IM_COL32(120, 60, 110, 255);
    if (category == "UI") return IM_COL32(45, 125, 115, 255);
    if (category == "Save") return IM_COL32(110, 100, 45, 255);
    if (category == "Game") return IM_COL32(100, 65, 160, 255);
    return IM_COL32(70, 100, 70, 255); // math, logic, vector, text, time
}

bool contains_ci(std::string_view hay, std::string_view needle) {
    if (needle.empty()) {
        return true;
    }
    auto lower = [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); };
    return std::search(hay.begin(), hay.end(), needle.begin(), needle.end(),
                       [&](char a, char b) { return lower(a) == lower(b); }) != hay.end();
}

bool input_string(const char* label, std::string& s, f32 width) {
    char buf[256];
    std::snprintf(buf, sizeof(buf), "%s", s.c_str());
    ImGui::SetNextItemWidth(width);
    if (ImGui::InputText(label, buf, sizeof(buf))) {
        s = buf;
        return true;
    }
    return false;
}

const char* kVariableTypes[] = { "Bool", "Number", "Vector", "String" };
PinType     variable_type_at(int i) {
    switch (i) {
    case 0: return PinType::Bool;
    case 2: return PinType::Vector;
    case 3: return PinType::String;
    default: return PinType::Number;
    }
}
int variable_type_index(PinType t) {
    switch (t) {
    case PinType::Bool: return 0;
    case PinType::Vector: return 2;
    case PinType::String: return 3;
    default: return 1;
    }
}
} // namespace

// =================================================================================================
// file / editing
// =================================================================================================
bool GraphEditor::open(const std::filesystem::path& file, std::string display) {
    if (is_open() && dirty_ && file != file_) {
        save(); // never lose edits when switching graphs
    }
    auto g = load_graph(file);
    if (!g) {
        AE_LOG_ERROR("Editor", "cannot open visual script {}: {}", display, g.error().message);
        return false;
    }
    graph_ = std::move(*g);
    file_ = file;
    display_ = std::move(display);
    undo_.clear();
    redo_.clear();
    selection_.clear();
    comment_selection_.clear();
    live_.clear();
    renaming_ = 0;
    dirty_ = false;
    compile_stale_ = true;
    scroll_ = Vec2(40.0f, 40.0f);
    zoom_ = 1.0f;
    return true;
}

bool GraphEditor::create(const std::filesystem::path& file, std::string display) {
    std::error_code ec;
    if (std::filesystem::exists(file, ec)) {
        AE_LOG_ERROR("Editor", "{} already exists", display);
        return false;
    }
    if (auto r = save_graph(make_starter_graph(), file); !r) {
        AE_LOG_ERROR("Editor", "cannot create {}: {}", display, r.error().message);
        return false;
    }
    return open(file, std::move(display));
}

bool GraphEditor::save() {
    if (!is_open()) {
        return false;
    }
    if (auto r = save_graph(graph_, file_); !r) {
        AE_LOG_ERROR("Editor", "saving {} failed: {}", display_, r.error().message);
        return false;
    }
    dirty_ = false;
    AE_LOG_INFO("Editor", "saved {}{}", display_, compiled().ok() ? "" : " (it has errors: the previous version keeps running)");
    return true;
}

void GraphEditor::close() {
    file_.clear();
    graph_ = {};
    undo_.clear();
    redo_.clear();
    selection_.clear();
    comment_selection_.clear();
    live_.clear();
    renaming_ = 0;
    focused_ = false;
    dirty_ = false;
}

const GraphCompileResult& GraphEditor::compiled() {
    if (compile_stale_) {
        compiled_ = compile_graph_to_lua(graph_, display_);
        compile_stale_ = false;
    }
    return compiled_;
}

void GraphEditor::snapshot() {
    undo_.push_back(graph_to_json(graph_));
    if (undo_.size() > 200) {
        undo_.erase(undo_.begin());
    }
    redo_.clear();
}

void GraphEditor::changed() {
    dirty_ = true;
    compile_stale_ = true;
}

bool GraphEditor::undo() {
    if (undo_.empty()) {
        return false;
    }
    redo_.push_back(graph_to_json(graph_));
    if (auto g = graph_from_json(undo_.back())) {
        graph_ = std::move(*g);
    }
    undo_.pop_back();
    selection_.clear();
    comment_selection_.clear();
    changed();
    return true;
}

bool GraphEditor::redo() {
    if (redo_.empty()) {
        return false;
    }
    undo_.push_back(graph_to_json(graph_));
    if (auto g = graph_from_json(redo_.back())) {
        graph_ = std::move(*g);
    }
    redo_.pop_back();
    selection_.clear();
    comment_selection_.clear();
    changed();
    return true;
}

u32 GraphEditor::add_node(std::string_view type, Vec2 canvas_pos) {
    snapshot();
    const u32 id = graph_.add_node(type, canvas_pos);
    if (id == 0) {
        undo_.pop_back();
        return 0;
    }
    selection_ = { id };
    comment_selection_.clear();
    changed();
    return id;
}

bool GraphEditor::connect(u32 from, std::string_view from_pin, u32 to, std::string_view to_pin) {
    const std::string before = graph_to_json(graph_);
    if (!graph_.connect(from, from_pin, to, to_pin)) {
        return false;
    }
    undo_.push_back(before);
    redo_.clear();
    changed();
    return true;
}

void GraphEditor::delete_selection() {
    if (selection_.empty() && comment_selection_.empty()) {
        return;
    }
    snapshot();
    for (u32 id : selection_) {
        graph_.remove_node(id);
    }
    std::erase_if(graph_.comments, [&](const GraphComment& c) { return comment_selection_.contains(c.id); });
    selection_.clear();
    comment_selection_.clear();
    changed();
}

// =================================================================================================
// selection, clipboard, comments, view
// =================================================================================================
void GraphEditor::select(std::set<u32> nodes, std::set<u32> comments) {
    selection_ = std::move(nodes);
    comment_selection_ = std::move(comments);
}

void GraphEditor::box_select(Vec2 a, Vec2 b, bool additive) {
    const Vec2 lo = glm::min(a, b);
    const Vec2 hi = glm::max(a, b);
    if (!additive) {
        selection_.clear();
        comment_selection_.clear();
    }
    for (const GraphNode& n : graph_.nodes) {
        const Vec2 end = n.position + node_size(n);
        if (n.position.x <= hi.x && n.position.y <= hi.y && end.x >= lo.x && end.y >= lo.y) {
            selection_.insert(n.id);
        }
    }
    for (const GraphComment& c : graph_.comments) { // only when wholly inside: boxes are big
        if (c.position.x >= lo.x && c.position.y >= lo.y && c.position.x + c.size.x <= hi.x &&
            c.position.y + c.size.y <= hi.y) {
            comment_selection_.insert(c.id);
        }
    }
}

std::string GraphEditor::copy_selection() const {
    if (selection_.empty() && comment_selection_.empty()) {
        return {};
    }
    VisualGraph         part;
    std::set<std::string> variables;
    for (const GraphNode& n : graph_.nodes) {
        if (selection_.contains(n.id)) {
            part.nodes.push_back(n);
            variables.insert(n.variable);
        }
    }
    for (const GraphLink& l : graph_.links) {
        if (selection_.contains(l.from_node) && selection_.contains(l.to_node)) {
            part.links.push_back(l);
        }
    }
    for (const GraphVariable& v : graph_.variables) {
        if (variables.contains(v.name)) {
            part.variables.push_back(v);
        }
    }
    for (const GraphComment& c : graph_.comments) {
        if (comment_selection_.contains(c.id)) {
            part.comments.push_back(c);
        }
    }
    return graph_to_json(part);
}

std::string GraphEditor::cut_selection() {
    std::string text = copy_selection();
    if (!text.empty()) {
        delete_selection();
    }
    return text;
}

bool GraphEditor::paste(std::string_view json, Vec2 canvas_pos) {
    const auto part = graph_from_json(json);
    if (!part || (part->nodes.empty() && part->comments.empty())) {
        return false;
    }
    Vec2 corner(1e30f);
    for (const GraphNode& n : part->nodes) {
        corner = glm::min(corner, n.position);
    }
    for (const GraphComment& c : part->comments) {
        corner = glm::min(corner, c.position);
    }
    const Vec2 offset = canvas_pos - corner;
    snapshot();
    for (const GraphVariable& v : part->variables) {
        if (graph_.find_variable(v.name) == nullptr) {
            graph_.variables.push_back(v);
        }
    }
    selection_.clear();
    comment_selection_.clear();
    std::unordered_map<u32, u32> ids;
    for (GraphNode n : part->nodes) {
        const u32 old = n.id;
        n.id = graph_.next_id();
        n.position += offset;
        ids[old] = n.id;
        selection_.insert(n.id);
        graph_.nodes.push_back(std::move(n));
    }
    for (const GraphLink& l : part->links) {
        const auto from = ids.find(l.from_node);
        const auto to = ids.find(l.to_node);
        if (from != ids.end() && to != ids.end()) {
            // connect() drops wires that no longer type-check (a same-named variable of another type).
            (void)graph_.connect(from->second, l.from_pin, to->second, l.to_pin);
        }
    }
    for (GraphComment c : part->comments) {
        u32 id = 1;
        for (const GraphComment& other : graph_.comments) {
            id = std::max(id, other.id + 1);
        }
        c.id = id;
        c.position += offset;
        comment_selection_.insert(id);
        graph_.comments.push_back(std::move(c));
    }
    changed();
    return true;
}

void GraphEditor::duplicate_selection() {
    const std::string text = copy_selection();
    if (const auto part = graph_from_json(text)) {
        Vec2 corner(1e30f);
        for (const GraphNode& n : part->nodes) {
            corner = glm::min(corner, n.position);
        }
        for (const GraphComment& c : part->comments) {
            corner = glm::min(corner, c.position);
        }
        (void)paste(text, corner + Vec2(30.0f));
    }
}

GraphComment* GraphEditor::find_comment(u32 id) {
    for (GraphComment& c : graph_.comments) {
        if (c.id == id) {
            return &c;
        }
    }
    return nullptr;
}

u32 GraphEditor::add_comment(Vec2 canvas_pos, Vec2 size, std::string title) {
    snapshot();
    u32 id = 1;
    for (const GraphComment& c : graph_.comments) {
        id = std::max(id, c.id + 1);
    }
    graph_.comments.push_back(GraphComment{ id, canvas_pos, size, std::move(title) });
    selection_.clear();
    comment_selection_ = { id };
    changed();
    return id;
}

u32 GraphEditor::comment_around_selection() {
    Vec2 lo(1e30f);
    Vec2 hi(-1e30f);
    for (u32 id : selection_) {
        if (const GraphNode* n = graph_.find(id)) {
            lo = glm::min(lo, n->position);
            hi = glm::max(hi, n->position + node_size(*n));
        }
    }
    if (lo.x > hi.x) {
        return 0;
    }
    return add_comment(lo - Vec2(16.0f, kHeader + 16.0f), hi - lo + Vec2(32.0f, kHeader + 32.0f), "Comment");
}

// Adds what the selected comments contain (nodes by their centre, comments wholly).
void GraphEditor::expand_move_set(std::set<u32>& nodes, std::set<u32>& comments) const {
    for (const GraphComment& outer : graph_.comments) {
        if (!comment_selection_.contains(outer.id)) {
            continue;
        }
        const Vec2 lo = outer.position;
        const Vec2 hi = outer.position + outer.size;
        for (const GraphNode& n : graph_.nodes) {
            const Vec2 mid = n.position + node_size(n) * 0.5f;
            if (mid.x >= lo.x && mid.y >= lo.y && mid.x <= hi.x && mid.y <= hi.y) {
                nodes.insert(n.id);
            }
        }
        for (const GraphComment& c : graph_.comments) {
            if (c.position.x >= lo.x && c.position.y >= lo.y && c.position.x + c.size.x <= hi.x &&
                c.position.y + c.size.y <= hi.y) {
                comments.insert(c.id);
            }
        }
    }
}

void GraphEditor::apply_move(const std::set<u32>& nodes, const std::set<u32>& comments, Vec2 delta) {
    for (u32 id : nodes) {
        if (GraphNode* n = graph_.find(id)) {
            n->position += delta;
        }
    }
    for (u32 id : comments) {
        if (GraphComment* c = find_comment(id)) {
            c->position += delta;
        }
    }
    changed();
}

void GraphEditor::move_selection(Vec2 delta) {
    std::set<u32> nodes = selection_;
    std::set<u32> comments = comment_selection_;
    expand_move_set(nodes, comments);
    if (nodes.empty() && comments.empty()) {
        return;
    }
    snapshot();
    apply_move(nodes, comments, delta);
}

u32 GraphEditor::insert_reroute(usize link, Vec2 canvas_pos) {
    if (link >= graph_.links.size()) {
        return 0;
    }
    const GraphLink l = graph_.links[link];
    snapshot();
    const u32 id = graph_.add_node(kRerouteType, canvas_pos - kRerouteSize * 0.5f);
    graph_.links.erase(graph_.links.begin() + static_cast<std::ptrdiff_t>(link));
    (void)graph_.connect(l.from_node, l.from_pin, id, "in");
    (void)graph_.connect(id, "out", l.to_node, l.to_pin);
    selection_ = { id };
    comment_selection_.clear();
    changed();
    return id;
}

void GraphEditor::fit_to_view() {
    if (canvas_size_.x <= 0.0f || canvas_size_.y <= 0.0f) {
        fit_pending_ = true; // not drawn yet
        return;
    }
    fit_pending_ = false;
    const bool all = selection_.empty() && comment_selection_.empty();
    Vec2       lo(1e30f);
    Vec2       hi(-1e30f);
    for (const GraphNode& n : graph_.nodes) {
        if (all || selection_.contains(n.id)) {
            lo = glm::min(lo, n.position);
            hi = glm::max(hi, n.position + node_size(n));
        }
    }
    for (const GraphComment& c : graph_.comments) {
        if (all || comment_selection_.contains(c.id)) {
            lo = glm::min(lo, c.position);
            hi = glm::max(hi, c.position + c.size);
        }
    }
    if (lo.x > hi.x) {
        scroll_ = Vec2(40.0f);
        zoom_ = 1.0f;
        return;
    }
    const Vec2 want = canvas_size_ / glm::max(hi - lo + Vec2(48.0f), Vec2(1.0f));
    const f32  limit = std::min({ want.x, want.y, 1.0f });
    zoom_ = kZoomSteps[0];
    for (const f32 step : kZoomSteps) {
        if (step <= limit) {
            zoom_ = step;
        }
    }
    scroll_ = canvas_size_ / (2.0f * zoom_) - (lo + hi) * 0.5f;
}

void GraphEditor::set_live_trace(const std::vector<std::pair<u64, f64>>& wires, f64 now) {
    live_.clear();
    live_.insert(wires.begin(), wires.end());
    live_now_ = now;
}

// =================================================================================================
// geometry
// =================================================================================================
Vec2 GraphEditor::node_size(const GraphNode& n) const {
    if (n.type == kRerouteType) {
        return kRerouteSize;
    }
    const NodeDef* d = find_node_def(n.type);
    if (d == nullptr) {
        return Vec2(kNodeWidth, kHeader + kRow);
    }
    bool wide = false;
    for (const PinDef& p : d->inputs) {
        if (graph_.pin_type(n, p.name, false) == PinType::Vector && graph_.input_link(n.id, p.name) == nullptr) {
            wide = true;
        }
    }
    const usize rows = std::max(d->inputs.size(), d->outputs.size()) + (d->uses_variable ? 1u : 0u);
    return Vec2(wide ? kWideNodeWidth : kNodeWidth, kHeader + static_cast<f32>(std::max<usize>(rows, 1)) * kRow + 6.0f);
}

Vec2 GraphEditor::pin_position(const GraphNode& n, std::string_view pin, bool output, const Vec2& origin) const {
    const NodeDef* d = find_node_def(n.type);
    if (d == nullptr) {
        return to_screen(n.position, origin);
    }
    const auto& pins = output ? d->outputs : d->inputs;
    usize       index = 0;
    for (; index < pins.size() && pins[index].name != pin; ++index) {
    }
    const f32  row = static_cast<f32>(index + (d->uses_variable ? 1u : 0u));
    const Vec2 size = node_size(n);
    const Vec2 local(output ? size.x : 0.0f, n.type == kRerouteType ? size.y * 0.5f : kHeader + (row + 0.5f) * kRow);
    return to_screen(n.position + local, origin);
}

GraphEditor::PinRef GraphEditor::pin_at(const Vec2& screen, const Vec2& origin) const {
    const f32 r = (kPinRadius + 4.0f) * zoom_;
    for (auto it = graph_.nodes.rbegin(); it != graph_.nodes.rend(); ++it) {
        const NodeDef* d = find_node_def(it->type);
        if (d == nullptr) {
            continue;
        }
        for (const bool out : { false, true }) {
            for (const PinDef& p : out ? d->outputs : d->inputs) {
                const Vec2 pp = pin_position(*it, p.name, out, origin);
                if (glm::length(pp - screen) <= r) {
                    return PinRef{ it->id, p.name, out };
                }
            }
        }
    }
    return {};
}

u32 GraphEditor::node_at(const Vec2& screen, const Vec2& origin) const {
    for (auto it = graph_.nodes.rbegin(); it != graph_.nodes.rend(); ++it) {
        const Vec2 a = to_screen(it->position, origin);
        const Vec2 b = to_screen(it->position + node_size(*it), origin);
        if (screen.x >= a.x && screen.y >= a.y && screen.x <= b.x && screen.y <= b.y) {
            return it->id;
        }
    }
    return 0;
}

u32 GraphEditor::comment_at(const Vec2& screen, const Vec2& origin, bool* resize_handle) const {
    for (auto it = graph_.comments.rbegin(); it != graph_.comments.rend(); ++it) {
        const Vec2 a = to_screen(it->position, origin);
        const Vec2 b = to_screen(it->position + it->size, origin);
        if (screen.x < a.x || screen.y < a.y || screen.x > b.x || screen.y > b.y) {
            continue;
        }
        if (screen.x >= b.x - kResizeHandle * zoom_ && screen.y >= b.y - kResizeHandle * zoom_) {
            *resize_handle = true;
            return it->id;
        }
        if (screen.y <= a.y + kHeader * zoom_) { // only the title bar grabs; the body stays canvas
            *resize_handle = false;
            return it->id;
        }
    }
    return 0;
}

usize GraphEditor::link_at(const Vec2& screen, const Vec2& origin) const {
    for (usize i = 0; i < graph_.links.size(); ++i) {
        const GraphLink& l = graph_.links[i];
        const GraphNode* from = graph_.find(l.from_node);
        const GraphNode* to = graph_.find(l.to_node);
        if (from == nullptr || to == nullptr) {
            continue;
        }
        const Vec2 p0 = pin_position(*from, l.from_pin, true, origin);
        const Vec2 p3 = pin_position(*to, l.to_pin, false, origin);
        const f32  dx = std::max(std::abs(p3.x - p0.x) * 0.5f, 40.0f * zoom_);
        const Vec2 p1 = p0 + Vec2(dx, 0.0f);
        const Vec2 p2 = p3 - Vec2(dx, 0.0f);
        for (int k = 0; k <= 48; ++k) {
            const f32  t = static_cast<f32>(k) / 48.0f;
            const f32  u = 1.0f - t;
            const Vec2 p = p0 * (u * u * u) + p1 * (3.0f * u * u * t) + p2 * (3.0f * u * t * t) + p3 * (t * t * t);
            if (glm::length(p - screen) <= 7.0f) {
                return i;
            }
        }
    }
    return graph_.links.size();
}

// =================================================================================================
// UI
// =================================================================================================
void GraphEditor::draw(bool* p_open, unsigned int dock_id) {
    focused_ = false;
    if (!is_open()) {
        return;
    }
    ImGui::SetNextWindowSize(ImVec2(1000.0f, 620.0f), ImGuiCond_FirstUseEver);
    if (!docked_once_ && dock_id != 0) { // open as a tab next to the Viewport (once per session)
        ImGui::SetNextWindowDockID(dock_id, ImGuiCond_Always);
        ImGui::SetNextWindowFocus();
    }
    docked_once_ = true;
    const std::string title = std::format("Visual Script - {}{}###VisualScript", display_, dirty_ ? " *" : "");
    if (!ImGui::Begin(title.c_str(), p_open, ImGuiWindowFlags_MenuBar)) {
        ImGui::End();
        return;
    }
    if (ImGui::BeginMenuBar()) {
        if (ImGui::BeginMenu("File")) {
            if (ImGui::MenuItem("Save", "Ctrl+S")) {
                save();
            }
            if (ImGui::MenuItem("Revert to saved", nullptr, false, dirty_)) {
                dirty_ = false; // discard the edits: open() would otherwise save them first
                (void)open(std::filesystem::path(file_), display_);
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Edit")) {
            if (ImGui::MenuItem("Undo", "Ctrl+Z", false, !undo_.empty())) {
                undo();
            }
            if (ImGui::MenuItem("Redo", "Ctrl+Y", false, !redo_.empty())) {
                redo();
            }
            const bool any = !selection_.empty() || !comment_selection_.empty();
            ImGui::Separator();
            if (ImGui::MenuItem("Cut", "Ctrl+X", false, any)) {
                ImGui::SetClipboardText(cut_selection().c_str());
            }
            if (ImGui::MenuItem("Copy", "Ctrl+C", false, any)) {
                ImGui::SetClipboardText(copy_selection().c_str());
            }
            if (ImGui::MenuItem("Paste", "Ctrl+V")) {
                const char* clip = ImGui::GetClipboardText();
                (void)paste(clip != nullptr ? clip : "", -scroll_ + canvas_size_ / (2.0f * zoom_));
            }
            if (ImGui::MenuItem("Duplicate", "Ctrl+D", false, any)) {
                duplicate_selection();
            }
            if (ImGui::MenuItem("Delete", "Del", false, any)) {
                delete_selection();
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Comment selection", "C", false, !selection_.empty())) {
                (void)comment_around_selection();
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("View")) {
            if (ImGui::MenuItem("Fit to view", "F")) {
                fit_to_view();
            }
            if (ImGui::MenuItem("Reset view")) {
                scroll_ = Vec2(40.0f, 40.0f);
                zoom_ = 1.0f;
            }
            ImGui::MenuItem("Show generated Lua", nullptr, &show_lua_);
            ImGui::EndMenu();
        }
        ImGui::EndMenuBar();
    }
    focused_ = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (focused_ && !ImGui::GetIO().WantTextInput) {
        const ImGuiIO& io = ImGui::GetIO();
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false)) {
            save();
        } else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z, false)) {
            io.KeyShift ? redo() : undo();
        } else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Y, false)) {
            redo();
        } else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_C, false)) {
            if (const std::string text = copy_selection(); !text.empty()) {
                ImGui::SetClipboardText(text.c_str());
            }
        } else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_X, false)) {
            if (const std::string text = cut_selection(); !text.empty()) {
                ImGui::SetClipboardText(text.c_str());
            }
        } else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_V, false)) {
            paste_requested_ = true; // the canvas knows where the mouse is
        } else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D, false)) {
            duplicate_selection();
        } else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A, false)) {
            box_select(Vec2(-1e30f), Vec2(1e30f), false);
        } else if (!io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F, false)) {
            fit_to_view();
        } else if (!io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_C, false)) {
            (void)comment_around_selection();
        } else if (ImGui::IsKeyPressed(ImGuiKey_Delete, false)) {
            delete_selection();
        }
    }

    ImGui::BeginChild("##sidebar", ImVec2(230.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX);
    draw_sidebar();
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginGroup();
    const f32 status_h = show_lua_ ? 220.0f : 74.0f;
    ImGui::BeginChild("##canvas", ImVec2(0.0f, -status_h), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollWithMouse);
    draw_canvas();
    ImGui::EndChild();
    ImGui::BeginChild("##status", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders);
    draw_status();
    ImGui::EndChild();
    ImGui::EndGroup();
    ImGui::End();
}

void GraphEditor::draw_sidebar() {
    ImGui::SeparatorText("Variables");
    ImGui::TextDisabled("per-entity values (script properties)");
    for (usize i = 0; i < graph_.variables.size(); ++i) {
        GraphVariable& v = graph_.variables[i];
        ImGui::PushID(static_cast<int>(i));
        std::string name = v.name;
        if (input_string("##name", name, 100.0f)) {
            if (ImGui::IsItemActive() && name != v.name) {
                snapshot();
                for (GraphNode& n : graph_.nodes) {
                    if (n.variable == v.name) {
                        n.variable = name;
                    }
                }
                v.name = name;
                changed();
            }
        }
        ImGui::SameLine();
        int type = variable_type_index(v.type);
        ImGui::SetNextItemWidth(70.0f);
        if (ImGui::Combo("##type", &type, kVariableTypes, IM_ARRAYSIZE(kVariableTypes))) {
            snapshot();
            v.type = variable_type_at(type);
            v.value = default_value(v.type);
            changed();
        }
        ImGui::SameLine();
        const bool remove = ImGui::SmallButton("x");
        // Default value.
        ImGui::Indent(8.0f);
        bool edited = false;
        if (v.type == PinType::Bool) {
            bool b = std::holds_alternative<bool>(v.value) && std::get<bool>(v.value);
            if (ImGui::Checkbox("default##d", &b)) {
                v.value = b;
                edited = true;
            }
        } else if (v.type == PinType::Number) {
            f32 f = std::holds_alternative<f64>(v.value) ? static_cast<f32>(std::get<f64>(v.value)) : 0.0f;
            ImGui::SetNextItemWidth(120.0f);
            if (ImGui::DragFloat("default##d", &f, 0.05f)) {
                v.value = static_cast<f64>(f);
                edited = true;
            }
        } else if (v.type == PinType::Vector) {
            Vec3 x = std::holds_alternative<Vec3>(v.value) ? std::get<Vec3>(v.value) : Vec3(0.0f);
            ImGui::SetNextItemWidth(170.0f);
            if (ImGui::DragFloat3("##d", &x.x, 0.05f)) {
                v.value = x;
                edited = true;
            }
        } else {
            std::string s = std::holds_alternative<std::string>(v.value) ? std::get<std::string>(v.value) : std::string();
            if (input_string("default##d", s, 120.0f)) {
                v.value = s;
                edited = true;
            }
        }
        if (ImGui::IsItemActivated()) {
            snapshot();
        }
        if (edited) {
            changed();
        }
        ImGui::Unindent(8.0f);
        ImGui::PopID();
        if (remove) {
            snapshot();
            graph_.variables.erase(graph_.variables.begin() + static_cast<std::ptrdiff_t>(i));
            changed();
            break;
        }
    }
    if (ImGui::Button("+ Variable")) {
        snapshot();
        std::string name;
        for (int k = 1;; ++k) {
            name = std::format("var{}", k);
            if (graph_.find_variable(name) == nullptr) {
                break;
            }
        }
        graph_.variables.push_back(GraphVariable{ name, PinType::Number, 0.0 });
        changed();
    }

    ImGui::SeparatorText("Nodes");
    ImGui::TextDisabled("click to add; or right-click the canvas");
    ImGui::SetNextItemWidth(-1.0f);
    const bool enter = ImGui::InputTextWithHint("##palette", "search nodes", palette_search_, sizeof(palette_search_),
                                                ImGuiInputTextFlags_EnterReturnsTrue);
    const bool  searching = palette_search_[0] != '\0';
    std::string category;
    bool        open_cat = false;
    bool        first = true;
    for (const NodeDef& d : node_library()) {
        if (searching && !contains_ci(d.title, palette_search_) && !contains_ci(d.category, palette_search_)) {
            continue;
        }
        if (d.category != category) {
            category = d.category;
            if (searching) {
                ImGui::SeparatorText(category.c_str());
                open_cat = true;
            } else {
                open_cat = ImGui::CollapsingHeader(category.c_str(),
                                                   category == "Events" ? ImGuiTreeNodeFlags_DefaultOpen : 0);
            }
        }
        if (open_cat) {
            ImGui::PushID(d.type.c_str());
            if (ImGui::Selectable(d.title.c_str()) || (searching && enter && first)) {
                add_from_palette(d.type);
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s", d.help.c_str());
            }
            ImGui::PopID();
            first = false;
        }
    }
}

void GraphEditor::add_from_palette(std::string_view type) {
    add_node(type, -scroll_ + Vec2(200.0f, 120.0f) / zoom_ + Vec2(static_cast<f32>(graph_.nodes.size() % 5) * 20.0f));
}

void GraphEditor::draw_status() {
    const GraphCompileResult& c = compiled();
    if (c.ok()) {
        ImGui::TextColored(ImVec4(0.4f, 0.85f, 0.4f, 1.0f), "Compiled OK");
        ImGui::SameLine();
        ImGui::TextDisabled("- %zu nodes, %zu wires. Save (Ctrl+S) to apply; attach it like a Lua script.",
                            graph_.nodes.size(), graph_.links.size());
    } else {
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%zu error(s):", c.errors.size());
        for (usize i = 0; i < c.errors.size(); ++i) {
            const GraphError& e = c.errors[i];
            const GraphNode*  n = graph_.find(e.node);
            const NodeDef*    d = n != nullptr ? find_node_def(n->type) : nullptr;
            const std::string line = std::format("{}: {}##err{}", d != nullptr ? d->title : std::string("graph"), e.message, i);
            if (ImGui::Selectable(line.c_str()) && n != nullptr) {
                selection_ = { n->id };
                focus_node_ = n->id;
            }
        }
    }
    if (show_lua_) {
        std::string lua = c.lua;
        ImGui::InputTextMultiline("##lua", lua.data(), lua.size() + 1, ImVec2(-1.0f, -1.0f), ImGuiInputTextFlags_ReadOnly);
    }
}

void GraphEditor::draw_node(u32 id, const Vec2& origin) {
    GraphNode* n = graph_.find(id);
    if (n == nullptr) {
        return;
    }
    const NodeDef* d = find_node_def(n->type);
    ImDrawList*    dl = ImGui::GetWindowDrawList();
    const Vec2     size = node_size(*n);
    const Vec2     a = to_screen(n->position, origin);
    const Vec2     b = a + size * zoom_;
    const f32      round = 6.0f * zoom_;
    const bool     selected = selection_.contains(id);
    bool           has_error = false;
    std::string    error_text;
    for (const GraphError& e : compiled().errors) {
        if (e.node == id) {
            has_error = true;
            error_text += e.message + "\n";
        }
    }
    if (n->type == kRerouteType) {
        const PinType t = graph_.pin_type(*n, "out", true);
        const ImU32   col = t == PinType::Exec || t != PinType::Any ? pin_color(t) : pin_color(PinType::Any);
        dl->AddRectFilled(iv(a), iv(b), IM_COL32(32, 34, 40, 235), size.y * 0.5f * zoom_);
        dl->AddRect(iv(a), iv(b), selected ? IM_COL32(255, 200, 80, 255) : IM_COL32(90, 92, 100, 255),
                    size.y * 0.5f * zoom_, 0, selected ? 2.5f * zoom_ : 1.0f);
        dl->AddLine(iv(pin_position(*n, "in", false, origin)), iv(pin_position(*n, "out", true, origin)), col, 3.0f * zoom_);
        dl->AddCircleFilled(iv(pin_position(*n, "in", false, origin)), kPinRadius * zoom_, col);
        dl->AddCircleFilled(iv(pin_position(*n, "out", true, origin)), kPinRadius * zoom_, col);
        return;
    }
    dl->AddRectFilled(iv(a), iv(b), IM_COL32(32, 34, 40, 235), round);
    dl->AddRectFilled(iv(a), ImVec2(b.x, a.y + kHeader * zoom_), header_color(d != nullptr ? d->category : ""), round,
                      ImDrawFlags_RoundCornersTop);
    dl->AddRect(iv(a), iv(b),
                has_error ? IM_COL32(255, 80, 70, 255) : selected ? IM_COL32(255, 200, 80, 255) : IM_COL32(15, 15, 18, 255),
                round, 0, has_error || selected ? 2.5f * zoom_ : 1.0f);
    const std::string title = d != nullptr ? d->title : "Unknown: " + n->type;
    dl->AddText(ImVec2(a.x + 8.0f * zoom_, a.y + (kHeader * zoom_ - ImGui::GetFontSize()) * 0.5f), IM_COL32_WHITE,
                title.c_str());
    const ImVec2 mouse = ImGui::GetMousePos();
    if (mouse.x >= a.x && mouse.x <= b.x && mouse.y >= a.y && mouse.y <= a.y + kHeader * zoom_ && !ImGui::IsAnyItemActive() &&
        ImGui::IsWindowHovered()) {
        ImGui::SetTooltip("%s%s%s", d != nullptr ? d->help.c_str() : "", has_error ? "\n\n" : "", error_text.c_str());
    }
    if (d == nullptr) {
        return;
    }
    ImGui::PushID(static_cast<int>(id));
    f32 row = 0.0f;
    auto row_y = [&](f32 r) { return a.y + (kHeader + (r + 0.5f) * kRow) * zoom_; };
    if (d->uses_variable) {
        ImGui::SetCursorScreenPos(ImVec2(a.x + 10.0f * zoom_, row_y(0.0f) - ImGui::GetFrameHeight() * 0.5f));
        ImGui::SetNextItemWidth((size.x - 20.0f) * zoom_);
        if (ImGui::BeginCombo("##var", n->variable.empty() ? "(variable)" : n->variable.c_str())) {
            for (const GraphVariable& v : graph_.variables) {
                if (ImGui::Selectable(v.name.c_str(), v.name == n->variable)) {
                    snapshot();
                    n->variable = v.name;
                    changed();
                }
            }
            if (graph_.variables.empty()) {
                ImGui::TextDisabled("add one in the Variables list");
            }
            ImGui::EndCombo();
        }
        row = 1.0f;
    }
    // Inputs: pin, label, literal widget when unconnected.
    for (usize i = 0; i < d->inputs.size(); ++i) {
        const PinDef& p = d->inputs[i];
        const PinType t = graph_.pin_type(*n, p.name, false);
        const Vec2    pp(a.x, row_y(row + static_cast<f32>(i)));
        const bool    linked = graph_.input_link(id, p.name) != nullptr ||
                            (t == PinType::Exec && std::any_of(graph_.links.begin(), graph_.links.end(), [&](const GraphLink& l) {
                                 return l.to_node == id && l.to_pin == p.name;
                             }));
        if (t == PinType::Exec) {
            const f32 s = kPinRadius * zoom_;
            dl->AddTriangleFilled(ImVec2(pp.x - s * 0.6f, pp.y - s), ImVec2(pp.x - s * 0.6f, pp.y + s), ImVec2(pp.x + s, pp.y),
                                  linked ? pin_color(t) : IM_COL32(120, 120, 120, 255));
        } else if (linked) {
            dl->AddCircleFilled(iv(pp), kPinRadius * zoom_, pin_color(t));
        } else {
            dl->AddCircle(iv(pp), kPinRadius * zoom_, pin_color(t), 0, 1.5f * zoom_);
        }
        if (t == PinType::Exec) {
            continue;
        }
        const ImVec2 label_pos(pp.x + 10.0f * zoom_, pp.y - ImGui::GetFontSize() * 0.5f);
        dl->AddText(label_pos, IM_COL32(210, 210, 215, 255), p.name.c_str());
        if (linked || t == PinType::Entity) {
            if (t == PinType::Entity && !linked) {
                dl->AddText(ImVec2(label_pos.x + ImGui::CalcTextSize(p.name.c_str()).x + 6.0f * zoom_, label_pos.y),
                            IM_COL32(130, 130, 140, 255), "(Self)");
            }
            continue;
        }
        const f32 x = label_pos.x + ImGui::CalcTextSize(p.name.c_str()).x + 6.0f * zoom_;
        ImGui::SetCursorScreenPos(ImVec2(x, pp.y - ImGui::GetFrameHeight() * 0.5f));
        // A copy: the node only stores a value once one is typed (old files stay as they were).
        const auto stored = n->values.find(p.name);
        GraphValue v = stored != n->values.end() ? stored->second
                                                 : default_value(t == PinType::Any ? PinType::String : t);
        // Stop short of the label of an output on the same row ("failed", "clicked", ...).
        const f32 beside = i < d->outputs.size() && d->outputs[i].name != "then"
                               ? ImGui::CalcTextSize(d->outputs[i].name.c_str()).x + 10.0f * zoom_
                               : 0.0f;
        const f32 w = std::max(40.0f * zoom_, b.x - x - 16.0f * zoom_ - beside);
        bool        edited = false;
        ImGui::PushID(p.name.c_str());
        if (t == PinType::Bool) {
            bool bv = std::holds_alternative<bool>(v) && std::get<bool>(v);
            if (ImGui::Checkbox("##v", &bv)) {
                v = bv;
                edited = true;
            }
        } else if (t == PinType::Number) {
            f32 f = std::holds_alternative<f64>(v) ? static_cast<f32>(std::get<f64>(v)) : 0.0f;
            ImGui::SetNextItemWidth(w);
            if (ImGui::DragFloat("##v", &f, 0.05f)) {
                v = static_cast<f64>(f);
                edited = true;
            }
        } else if (t == PinType::Vector) {
            Vec3 x3 = std::holds_alternative<Vec3>(v) ? std::get<Vec3>(v) : Vec3(0.0f);
            ImGui::SetNextItemWidth(w);
            if (ImGui::DragFloat3("##v", &x3.x, 0.05f)) {
                v = x3;
                edited = true;
            }
        } else if (p.name == "anchor") {
            const std::string s = std::holds_alternative<std::string>(v) ? std::get<std::string>(v) : std::string();
            ImGui::SetNextItemWidth(w);
            if (ImGui::BeginCombo("##v", s.c_str())) {
                for (const char* name : kAnchors) {
                    if (ImGui::Selectable(name, s == name)) {
                        snapshot(); // here, not on activation: opening the list changes nothing
                        v = std::string(name);
                        n->values[p.name] = v;
                        changed();
                    }
                }
                ImGui::EndCombo();
            }
        } else {
            std::string s = std::holds_alternative<std::string>(v) ? std::get<std::string>(v) : std::string();
            if (input_string("##v", s, w)) {
                v = s;
                edited = true;
            }
        }
        if (ImGui::IsItemActivated() && p.name != "anchor") {
            snapshot();
        }
        if (edited) {
            n->values[p.name] = v;
            changed();
        }
        ImGui::PopID();
    }
    // Outputs: label right-aligned, pin on the right edge.
    for (usize i = 0; i < d->outputs.size(); ++i) {
        const PinDef& p = d->outputs[i];
        const PinType t = graph_.pin_type(*n, p.name, true);
        const Vec2    pp(b.x, row_y(row + static_cast<f32>(i)));
        const bool    linked = std::any_of(graph_.links.begin(), graph_.links.end(),
                                           [&](const GraphLink& l) { return l.from_node == id && l.from_pin == p.name; });
        if (t == PinType::Exec) {
            const f32 s = kPinRadius * zoom_;
            dl->AddTriangleFilled(ImVec2(pp.x - s * 0.6f, pp.y - s), ImVec2(pp.x - s * 0.6f, pp.y + s), ImVec2(pp.x + s, pp.y),
                                  linked ? pin_color(t) : IM_COL32(120, 120, 120, 255));
        } else if (linked) {
            dl->AddCircleFilled(iv(pp), kPinRadius * zoom_, pin_color(t));
        } else {
            dl->AddCircle(iv(pp), kPinRadius * zoom_, pin_color(t), 0, 1.5f * zoom_);
        }
        if (t != PinType::Exec || p.name != "then" || d->outputs.size() > 1) {
            const ImVec2 ts = ImGui::CalcTextSize(p.name.c_str());
            dl->AddText(ImVec2(pp.x - ts.x - 10.0f * zoom_, pp.y - ts.y * 0.5f), IM_COL32(210, 210, 215, 255), p.name.c_str());
        }
    }
    ImGui::PopID();
}

void GraphEditor::draw_comments(const Vec2& origin) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (GraphComment& c : graph_.comments) {
        const Vec2 a = to_screen(c.position, origin);
        const Vec2 b = to_screen(c.position + c.size, origin);
        const bool selected = comment_selection_.contains(c.id);
        dl->AddRectFilled(iv(a), iv(b), IM_COL32(90, 110, 160, 36), 6.0f * zoom_);
        dl->AddRectFilled(iv(a), ImVec2(b.x, a.y + kHeader * zoom_), IM_COL32(90, 110, 160, 130), 6.0f * zoom_,
                          ImDrawFlags_RoundCornersTop);
        dl->AddRect(iv(a), iv(b), selected ? IM_COL32(255, 200, 80, 255) : IM_COL32(110, 130, 180, 160), 6.0f * zoom_, 0,
                    selected ? 2.5f * zoom_ : 1.0f);
        const f32 h = kResizeHandle * zoom_;
        dl->AddTriangleFilled(ImVec2(b.x - h, b.y - 2.0f), ImVec2(b.x - 2.0f, b.y - h), ImVec2(b.x - 2.0f, b.y - 2.0f),
                              IM_COL32(150, 170, 220, 170));
        if (renaming_ != c.id) {
            dl->AddText(ImVec2(a.x + 8.0f * zoom_, a.y + (kHeader * zoom_ - ImGui::GetFontSize()) * 0.5f), IM_COL32_WHITE,
                        c.title.c_str());
            continue;
        }
        ImGui::PushID(static_cast<int>(c.id));
        ImGui::SetCursorScreenPos(ImVec2(a.x + 4.0f * zoom_, a.y + 2.0f * zoom_));
        if (rename_focus_) {
            ImGui::SetKeyboardFocusHere();
        }
        std::string title = c.title;
        if (input_string("##comment", title, std::max(b.x - a.x - 8.0f * zoom_, 40.0f))) {
            c.title = title;
            changed();
        }
        if (!rename_focus_ && !ImGui::IsItemActive()) {
            renaming_ = 0;
            if (!undo_.empty() && undo_.back() == graph_to_json(graph_)) {
                undo_.pop_back();
            }
        }
        rename_focus_ = false;
        ImGui::PopID();
    }
}

void GraphEditor::draw_canvas() {
    ImDrawList*  dl = ImGui::GetWindowDrawList();
    const Vec2   origin = vv(ImGui::GetCursorScreenPos());
    const Vec2   canvas_size = vv(ImGui::GetContentRegionAvail());
    const Vec2   mouse = vv(ImGui::GetMousePos());
    ImGuiIO&     io = ImGui::GetIO();
    const bool   hovered = ImGui::IsWindowHovered();

    canvas_size_ = canvas_size;
    if (fit_pending_) {
        fit_to_view();
    }
    if (paste_requested_) {
        paste_requested_ = false;
        const char* clip = ImGui::GetClipboardText();
        (void)paste(clip != nullptr ? clip : "",
                    hovered ? to_canvas(mouse, origin) : -scroll_ + canvas_size / (2.0f * zoom_));
    }

    if (focus_node_ != 0) {
        if (const GraphNode* n = graph_.find(focus_node_)) {
            scroll_ = -n->position + canvas_size / (2.0f * zoom_) - node_size(*n) * 0.5f;
        }
        focus_node_ = 0;
    }

    // Grid.
    const f32 grid = 32.0f * zoom_;
    dl->AddRectFilled(iv(origin), iv(origin + canvas_size), IM_COL32(22, 23, 27, 255));
    for (f32 x = std::fmod(scroll_.x * zoom_, grid); x < canvas_size.x; x += grid) {
        dl->AddLine(ImVec2(origin.x + x, origin.y), ImVec2(origin.x + x, origin.y + canvas_size.y), IM_COL32(40, 42, 48, 255));
    }
    for (f32 y = std::fmod(scroll_.y * zoom_, grid); y < canvas_size.y; y += grid) {
        dl->AddLine(ImVec2(origin.x, origin.y + y), ImVec2(origin.x + canvas_size.x, origin.y + y), IM_COL32(40, 42, 48, 255));
    }
    if (graph_.nodes.empty()) {
        dl->AddText(iv(origin + Vec2(16.0f)), IM_COL32(150, 150, 160, 255),
                    "Right-click to add nodes; drag empty space to move around (Shift+drag selects). Start from an event, then wire actions.");
    }

    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * zoom_);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.0f * zoom_, 1.0f * zoom_));

    draw_comments(origin);

    // Wires (behind the nodes).
    auto bezier = [&](const Vec2& p0, const Vec2& p1, ImU32 col, f32 thick) {
        const f32 dx = std::max(std::abs(p1.x - p0.x) * 0.5f, 40.0f * zoom_);
        dl->AddBezierCubic(iv(p0), ImVec2(p0.x + dx, p0.y), ImVec2(p1.x - dx, p1.y), iv(p1), col, thick);
    };
    for (const GraphLink& l : graph_.links) {
        const GraphNode* from = graph_.find(l.from_node);
        const GraphNode* to = graph_.find(l.to_node);
        if (from == nullptr || to == nullptr) {
            continue;
        }
        const PinType t = graph_.pin_type(*from, l.from_pin, true);
        const Vec2    p0 = pin_position(*from, l.from_pin, true, origin);
        const Vec2    p1 = pin_position(*to, l.to_pin, false, origin);
        if (t == PinType::Exec && !live_.empty()) { // glow where execution just passed
            const NodeDef* d = find_node_def(from->type);
            for (usize i = 0; d != nullptr && i < d->outputs.size(); ++i) {
                if (d->outputs[i].name != l.from_pin) {
                    continue;
                }
                const auto hit = live_.find(graph_trace_key(from->id, static_cast<u32>(i)));
                if (hit != live_.end() && live_now_ - hit->second < kGlowSeconds) {
                    const f32 k = 1.0f - static_cast<f32>((live_now_ - hit->second) / kGlowSeconds);
                    bezier(p0, p1, IM_COL32(255, 150, 30, static_cast<int>(90.0f * k)), 13.0f * zoom_);
                    bezier(p0, p1, IM_COL32(255, 190, 60, static_cast<int>(230.0f * k)), 6.0f * zoom_);
                }
            }
        }
        bezier(p0, p1, pin_color(t), (t == PinType::Exec ? 3.0f : 2.2f) * zoom_);
    }
    // Nodes (copy the ids: drawing may edit the graph).
    std::vector<u32> ids;
    for (const GraphNode& n : graph_.nodes) {
        ids.push_back(n.id);
    }
    for (u32 id : ids) {
        draw_node(id, origin);
    }
    // Wire being dragged.
    if (drag_) {
        if (const GraphNode* n = graph_.find(drag_.node)) {
            const Vec2    p = pin_position(*n, drag_.pin, drag_.output, origin);
            const PinType t = graph_.pin_type(*n, drag_.pin, drag_.output);
            drag_.output ? bezier(p, mouse, pin_color(t), 2.5f * zoom_) : bezier(mouse, p, pin_color(t), 2.5f * zoom_);
        }
    }
    // Box selection rectangle.
    if (boxing_) {
        const Vec2 a = to_screen(box_start_, origin);
        dl->AddRectFilled(iv(glm::min(a, mouse)), iv(glm::max(a, mouse)), IM_COL32(90, 150, 255, 40));
        dl->AddRect(iv(glm::min(a, mouse)), iv(glm::max(a, mouse)), IM_COL32(120, 180, 255, 200));
    }
    ImGui::PopStyleVar();
    ImGui::PopFont();

    // ---- interaction (after the widgets, so their hover / active state is known) ----
    const bool widget = ImGui::IsAnyItemActive() || ImGui::IsAnyItemHovered();
    bool       handled = false;
    if (hovered && !widget && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !pin_at(mouse, origin) &&
        node_at(mouse, origin) == 0) {
        bool handle = false;
        if (const u32 c = comment_at(mouse, origin, &handle); c != 0 && !handle) {
            renaming_ = c;
            rename_focus_ = true;
            snapshot();
            handled = true;
        } else if (const usize link = link_at(mouse, origin); link < graph_.links.size()) {
            (void)insert_reroute(link, to_canvas(mouse, origin));
            handled = true;
        }
    }
    if (!handled && hovered && !widget && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        auto start_move = [&]() {
            move_nodes_ = selection_;
            move_comments_ = comment_selection_;
            expand_move_set(move_nodes_, move_comments_);
            moving_ = true;
            undo_.push_back(graph_to_json(graph_)); // dropped again below if nothing moved
            redo_.clear();
        };
        bool handle = false;
        if (PinRef pin = pin_at(mouse, origin)) {
            if (io.KeyAlt) { // clear every wire of the pin
                snapshot();
                std::erase_if(graph_.links, [&](const GraphLink& l) {
                    return pin.output ? (l.from_node == pin.node && l.from_pin == pin.pin)
                                      : (l.to_node == pin.node && l.to_pin == pin.pin);
                });
                changed();
            } else if (!pin.output && graph_.pin_type(*graph_.find(pin.node), pin.pin, false) != PinType::Exec) {
                if (const GraphLink* l = graph_.input_link(pin.node, pin.pin)) { // pick the wire up
                    snapshot();
                    drag_ = PinRef{ l->from_node, l->from_pin, true };
                    graph_.disconnect_input(pin.node, pin.pin);
                    changed();
                } else {
                    drag_ = pin;
                }
            } else {
                drag_ = pin;
            }
        } else if (const u32 id = node_at(mouse, origin)) {
            if (io.KeyCtrl || io.KeyShift) {
                selection_.contains(id) ? (void)selection_.erase(id) : (void)selection_.insert(id);
            } else if (!selection_.contains(id)) {
                selection_ = { id };
                comment_selection_.clear();
            }
            start_move();
        } else if (io.KeyShift) {
            boxing_ = true;
            box_start_ = to_canvas(mouse, origin);
        } else if (const u32 c = comment_at(mouse, origin, &handle)) {
            if (handle) {
                resizing_ = c;
                undo_.push_back(graph_to_json(graph_));
                redo_.clear();
            } else {
                if (!comment_selection_.contains(c)) {
                    if (!io.KeyCtrl) {
                        selection_.clear();
                        comment_selection_.clear();
                    }
                    comment_selection_.insert(c);
                }
                start_move();
            }
        } else {
            selection_.clear();
            comment_selection_.clear();
            panning_left_ = true; // dragging empty canvas scrolls the view (a click just deselects)
        }
    }
    if (boxing_ && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        box_select(box_start_, to_canvas(mouse, origin), true);
        boxing_ = false;
    }
    if (panning_left_) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            scroll_ += vv(io.MouseDelta) / zoom_;
            if (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
            }
        } else {
            panning_left_ = false;
        }
    }
    if (moving_ || resizing_ != 0) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f) {
                if (moving_) {
                    apply_move(move_nodes_, move_comments_, vv(io.MouseDelta) / zoom_);
                } else if (GraphComment* c = find_comment(resizing_)) {
                    c->size = glm::max(to_canvas(mouse, origin) - c->position, Vec2(120.0f, 60.0f));
                    changed();
                }
            }
        } else {
            moving_ = false;
            resizing_ = 0;
            if (!undo_.empty() && undo_.back() == graph_to_json(graph_)) {
                undo_.pop_back(); // a click without a move is not an edit
            }
        }
    }
    if (drag_ && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        const PinRef target = pin_at(mouse, origin);
        if (target && target.output != drag_.output) {
            drag_.output ? connect(drag_.node, drag_.pin, target.node, target.pin)
                         : connect(target.node, target.pin, drag_.node, drag_.pin);
        } else if (!target && hovered) { // dropped on empty space: create a node and wire it
            open_menu_ = true;
            menu_connect_ = drag_;
            menu_canvas_pos_ = to_canvas(mouse, origin);
        }
        drag_ = {};
    }
    // Pan (right / middle drag), context menu (right click), zoom (wheel).
    if (hovered && (ImGui::IsMouseDragging(ImGuiMouseButton_Right, 4.0f) || ImGui::IsMouseDragging(ImGuiMouseButton_Middle))) {
        panning_ = true;
    }
    if (panning_) {
        scroll_ += vv(io.MouseDelta) / zoom_;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Right) && !ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
            panning_ = false;
        }
    } else if (hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
        open_menu_ = true;
        menu_connect_ = {};
        menu_canvas_pos_ = to_canvas(mouse, origin);
    }
    if (hovered && io.MouseWheel != 0.0f && !widget) {
        const Vec2 before = to_canvas(mouse, origin);
        constexpr int        kCount = static_cast<int>(std::size(kZoomSteps));
        int                  cur = 0;
        for (int k = 0; k < kCount; ++k) {
            if (std::abs(kZoomSteps[k] - zoom_) < std::abs(kZoomSteps[cur] - zoom_)) {
                cur = k;
            }
        }
        cur = std::clamp(cur + (io.MouseWheel > 0.0f ? 1 : -1), 0, kCount - 1);
        zoom_ = kZoomSteps[cur];
        scroll_ += to_canvas(mouse, origin) - before; // keep the point under the cursor
    }
    draw_create_menu();
}

void GraphEditor::draw_create_menu() {
    if (open_menu_) {
        ImGui::OpenPopup("##create");
        search_[0] = '\0';
        open_menu_ = false;
    }
    if (!ImGui::BeginPopup("##create")) {
        return;
    }
    if (ImGui::IsWindowAppearing()) {
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(220.0f);
    ImGui::InputTextWithHint("##search", "search nodes", search_, sizeof(search_));
    const GraphNode* from = menu_connect_ ? graph_.find(menu_connect_.node) : nullptr;
    const PinType    want = from != nullptr ? graph_.pin_type(*from, menu_connect_.pin, menu_connect_.output) : PinType::Exec;
    // A node fits the dropped wire if it has a compatible pin on the other side.
    auto fits = [&](const NodeDef& d, std::string* pin_name) {
        if (from == nullptr) {
            return true;
        }
        if (d.type == kRerouteType) {
            if (pin_name != nullptr) {
                *pin_name = menu_connect_.output ? "in" : "out";
            }
            return true;
        }
        for (const PinDef& p : menu_connect_.output ? d.inputs : d.outputs) {
            const bool ok = menu_connect_.output ? pins_compatible(want, p.type) : pins_compatible(p.type, want);
            if (ok) {
                if (pin_name != nullptr) {
                    *pin_name = p.name;
                }
                return true;
            }
        }
        return false;
    };
    std::string category;
    int         shown = 0;
    ImGui::BeginChild("##list", ImVec2(260.0f, 320.0f));
    for (const NodeDef& d : node_library()) {
        if (!contains_ci(d.title, search_) && !contains_ci(d.category, search_)) {
            continue;
        }
        if (!fits(d, nullptr)) {
            continue;
        }
        if (d.category != category) {
            category = d.category;
            ImGui::SeparatorText(category.c_str());
        }
        ++shown;
        if (ImGui::Selectable(d.title.c_str())) {
            const u32 id = add_node(d.type, menu_canvas_pos_);
            std::string pin;
            if (id != 0 && from != nullptr && fits(d, &pin)) {
                menu_connect_.output ? graph_.connect(menu_connect_.node, menu_connect_.pin, id, pin)
                                     : graph_.connect(id, pin, menu_connect_.node, menu_connect_.pin);
                changed(); // part of the same undo step as the new node
            }
            ImGui::CloseCurrentPopup();
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", d.help.c_str());
        }
    }
    if (shown == 0) {
        ImGui::TextDisabled("no matching node");
    }
    ImGui::EndChild();
    ImGui::EndPopup();
}

} // namespace aether::editor
