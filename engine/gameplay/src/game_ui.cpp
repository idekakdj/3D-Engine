// game_ui.cpp — layout, hit testing and ImGui draw-list rendering of the game UI (see game_ui.h).
#include "game_ui.h"

#include "aether/core/log.h"

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <functional>
#include <iterator>

namespace aether::gameplay {

std::optional<UiAnchor> ui_anchor_from_name(std::string_view name) {
    static constexpr std::string_view kNames[] = { "top_left",    "top",    "top_right",   "left",  "center",
                                                   "right",       "bottom_left", "bottom", "bottom_right" };
    for (usize i = 0; i < std::size(kNames); ++i) {
        if (name == kNames[i]) {
            return static_cast<UiAnchor>(i);
        }
    }
    return std::nullopt;
}

Vec2 ui_anchor_fraction(UiAnchor anchor) {
    const u32 i = static_cast<u32>(anchor);
    return Vec2(static_cast<f32>(i % 3), static_cast<f32>(i / 3)) * 0.5f;
}

Vec2 ui_virtual_size(const Vec2& surface) {
    if (!(surface.x > 0.0f) || !(surface.y > 0.0f)) {
        return Vec2(1920.0f, kUiVirtualHeight);
    }
    return Vec2(surface.x * kUiVirtualHeight / surface.y, kUiVirtualHeight);
}

UiRect ui_layout(UiAnchor anchor, const Vec2& offset, const Vec2& box, const Vec2& virtual_size, UiAlign align) {
    const Vec2 f = ui_anchor_fraction(anchor);
    Vec2       self = f;
    if (align != UiAlign::Auto) {
        self.x = align == UiAlign::Left ? 0.0f : align == UiAlign::Center ? 0.5f : 1.0f;
    }
    const Vec2 min = virtual_size * f + offset - box * self;
    return UiRect{ min, min + box };
}

std::string ui_truncate(std::string_view text) {
    if (text.size() <= kMaxUiText) {
        return std::string(text);
    }
    usize n = kMaxUiText;
    while (n > 0 && (static_cast<unsigned char>(text[n]) & 0xC0) == 0x80) {
        --n;
    }
    return std::string(text.substr(0, n));
}

void GameUi::begin_frame() {
    commands_.clear();
    previous_ = std::move(buttons_);
    buttons_.clear();
    input_            = pending_;
    pending_.pressed  = false; // edges are consumed once
    pending_.released = false;
    if (!input_.down && !input_.released && !input_.pressed) {
        active_ = 0;
    }
}

void GameUi::reset() {
    commands_.clear();
    buttons_.clear();
    previous_.clear();
    pending_ = input_ = UiInput{};
    active_           = 0;
}

bool GameUi::push(UiCommand command) {
    if (commands_.size() >= kMaxUiCommands) {
        if (!warned_) {
            AE_LOG_WARN("Game", "ui: more than {} elements in one frame; the rest are dropped", kMaxUiCommands);
            warned_ = true;
        }
        return false;
    }
    commands_.push_back(std::move(command));
    return true;
}

bool GameUi::button(UiCommand command) {
    command.kind = UiKind::Button;
    if (!(command.size.x > 0.0f)) {
        command.size.x = std::max(240.0f, static_cast<f32>(command.text.size()) * command.font_size * 0.55f +
                                              command.font_size * 1.5f);
    }
    if (!(command.size.y > 0.0f)) {
        command.size.y = command.font_size * 2.0f;
    }
    const UiRect rect = ui_layout(command.anchor, command.offset, command.size, virtual_size());
    u64          id   = std::hash<std::string>{}(command.text);
    for (const f32 v : { command.offset.x, command.offset.y, static_cast<f32>(command.anchor) }) {
        id = id * 1099511628211ull ^ std::hash<f32>{}(v);
    }
    id |= 1; // 0 means none

    const Vec2 mouse = input_.mouse * (virtual_size().y / std::max(surface_.y, 1.0f));
    // Of overlapping buttons the one drawn last (on top) wins, going by the previous frame.
    u64 top = 0;
    for (const Button& b : previous_) {
        if (b.rect.contains(mouse)) {
            top = b.id;
        }
    }
    const bool over = input_.hovered && rect.contains(mouse) && (top == 0 || top == id);
    if (over && input_.pressed) {
        active_ = id;
    }
    const bool clicked = over && input_.released && active_ == id;
    if (input_.released && active_ == id) {
        active_ = 0;
    }
    command.hovered = over;
    command.held    = over && active_ == id && input_.down;
    if (!push(std::move(command))) {
        return false;
    }
    buttons_.push_back(Button{ id, rect });
    return clicked;
}

namespace {

ImU32 to_u32(const Vec4& c) { return ImGui::ColorConvertFloat4ToU32(ImVec4(c.r, c.g, c.b, c.a)); }

} // namespace

void GameUi::render(ImDrawList& list, const Vec2& origin, const Vec2& size, ImFont* font) const {
    if (!(size.x >= 1.0f) || !(size.y >= 1.0f)) {
        return;
    }
    if (font == nullptr) {
        font = ImGui::GetFont();
    }
    const f32  scale = size.y / kUiVirtualHeight;
    const Vec2 vsize = ui_virtual_size(size);
    auto       px    = [&](const Vec2& v) { return ImVec2(origin.x + v.x * scale, origin.y + v.y * scale); };
    auto       text  = [&](const Vec2& at, f32 font_size, const Vec4& color, const std::string& s, bool shadow) {
        const f32   h = std::max(font_size * scale, 1.0f);
        const char* b = s.data();
        const char* e = b + s.size();
        if (shadow) {
            const f32    d = std::max(h * 0.07f, 1.0f);
            const ImVec2 p = px(at);
            list.AddText(font, h, ImVec2(p.x + d, p.y + d), to_u32(Vec4(0.0f, 0.0f, 0.0f, 0.7f * color.a)), b, e);
        }
        list.AddText(font, h, px(at), to_u32(color), b, e);
    };
    auto measure = [&](f32 font_size, const std::string& s) {
        const f32    h = std::max(font_size * scale, 1.0f);
        const ImVec2 m = font->CalcTextSizeA(h, FLT_MAX, 0.0f, s.data(), s.data() + s.size());
        return Vec2(m.x, m.y) / scale;
    };

    list.PushClipRect(ImVec2(origin.x, origin.y), ImVec2(origin.x + size.x, origin.y + size.y), true);
    for (const UiCommand& c : commands_) {
        if (c.kind == UiKind::Text) {
            const UiRect r = ui_layout(c.anchor, c.offset, measure(c.font_size, c.text), vsize, c.align);
            text(r.min, c.font_size, c.color, c.text, c.shadow);
            continue;
        }
        const UiRect r        = ui_layout(c.anchor, c.offset, c.size, vsize);
        const f32    rounding = std::min(14.0f, std::min(c.size.x, c.size.y) * 0.5f) * scale;
        switch (c.kind) {
        case UiKind::Rect: list.AddRectFilled(px(r.min), px(r.max), to_u32(c.color)); break;
        case UiKind::Panel:
            list.AddRectFilled(px(r.min), px(r.max), to_u32(c.color), rounding);
            list.AddRect(px(r.min), px(r.max), to_u32(Vec4(1.0f, 1.0f, 1.0f, 0.18f * c.color.a)), rounding, 0,
                         std::max(2.0f * scale, 1.0f));
            break;
        case UiKind::Bar:
            list.AddRectFilled(px(r.min), px(r.max), to_u32(c.background), rounding);
            if (c.value > 0.0f) {
                const Vec2 end(r.min.x + c.size.x * c.value, r.max.y);
                list.AddRectFilled(px(r.min), px(end), to_u32(c.color), std::min(rounding, c.size.x * c.value * 0.5f * scale));
            }
            break;
        case UiKind::Image:
            if (c.texture != 0) {
                list.AddImage(static_cast<ImTextureID>(c.texture), px(r.min), px(r.max), ImVec2(0, 0), ImVec2(1, 1),
                              to_u32(c.color));
            }
            break;
        case UiKind::Button: {
            const f32  light = c.held ? 0.8f : c.hovered ? 1.25f : 1.0f;
            const Vec4 face(std::min(c.color.r * light, 1.0f), std::min(c.color.g * light, 1.0f),
                            std::min(c.color.b * light, 1.0f), c.color.a);
            list.AddRectFilled(px(r.min), px(r.max), to_u32(face), rounding);
            list.AddRect(px(r.min), px(r.max), to_u32(Vec4(1.0f, 1.0f, 1.0f, c.hovered ? 0.9f : 0.3f)), rounding, 0,
                         std::max((c.hovered ? 3.0f : 2.0f) * scale, 1.0f));
            const Vec2 m     = measure(c.font_size, c.text);
            const f32  inset = c.font_size * 0.6f;
            const f32  x     = c.align == UiAlign::Left    ? r.min.x + inset
                               : c.align == UiAlign::Right ? r.max.x - inset - m.x
                                                           : (r.min.x + r.max.x - m.x) * 0.5f;
            list.PushClipRect(px(r.min), px(r.max), true);
            text(Vec2(x, (r.min.y + r.max.y - m.y) * 0.5f), c.font_size, c.text_color, c.text, c.shadow);
            list.PopClipRect();
            break;
        }
        case UiKind::Text: break;
        }
    }
    list.PopClipRect();
}

} // namespace aether::gameplay
