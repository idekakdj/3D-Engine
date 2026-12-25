// game_ui.h — PRIVATE: the immediate-mode game UI (layout, button hit testing, command list).
//
// Layouts use a virtual resolution of 1080 lines: a virtual pixel is surface_height / 1080 real
// pixels, and the virtual width follows the surface's aspect ratio. An element is placed at its
// anchor point plus (x right, y down); the same fraction of the element's box sits on that point
// (bottom_right puts the box's bottom-right corner there).
#pragma once

#include "aether/core/math.h"
#include "aether/core/types.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct ImDrawList;
struct ImFont;

namespace aether::gameplay {

inline constexpr f32   kUiVirtualHeight = 1080.0f;
inline constexpr usize kMaxUiCommands   = 1024; // per frame; further ones are dropped
inline constexpr usize kMaxUiText       = 512;  // bytes; longer text is cut

enum class UiAnchor : u8 { TopLeft, Top, TopRight, Left, Center, Right, BottomLeft, Bottom, BottomRight };
enum class UiAlign : u8 { Auto, Left, Center, Right };
enum class UiKind : u8 { Text, Rect, Panel, Bar, Image, Button };

[[nodiscard]] std::optional<UiAnchor> ui_anchor_from_name(std::string_view name);
// (0, 0) top left .. (1, 1) bottom right.
[[nodiscard]] Vec2 ui_anchor_fraction(UiAnchor anchor);
[[nodiscard]] Vec2 ui_virtual_size(const Vec2& surface_pixels);

struct UiRect {
    Vec2 min{ 0.0f };
    Vec2 max{ 0.0f };
    [[nodiscard]] bool contains(const Vec2& p) const { return p.x >= min.x && p.y >= min.y && p.x < max.x && p.y < max.y; }
};
// The element's rectangle in virtual pixels. `align` (text) overrides the horizontal fraction.
[[nodiscard]] UiRect ui_layout(UiAnchor anchor, const Vec2& offset, const Vec2& box, const Vec2& virtual_size,
                               UiAlign align = UiAlign::Auto);
[[nodiscard]] std::string ui_truncate(std::string_view text); // at a UTF-8 boundary

struct UiCommand {
    UiKind      kind   = UiKind::Text;
    UiAnchor    anchor = UiAnchor::TopLeft;
    UiAlign     align  = UiAlign::Auto;
    Vec2        offset{ 0.0f };
    Vec2        size{ 0.0f };     // virtual pixels (unused for text)
    f32         font_size = 36.0f;
    f32         value     = 0.0f; // bar fill 0..1
    Vec4        color{ 1.0f };    // text / rect / panel / button face / bar fill / image tint
    Vec4        text_color{ 1.0f };
    Vec4        background{ 0.0f, 0.0f, 0.0f, 0.6f }; // bar
    bool        shadow  = true;
    bool        hovered = false; // set by button()
    bool        held    = false;
    u64         texture = 0;     // ImGui texture id
    std::string text;
};

// Mouse state for one update, in surface pixels relative to the surface's top left corner.
struct UiInput {
    Vec2 mouse{ -1.0f };
    bool hovered  = false;
    bool down     = false;
    bool pressed  = false;
    bool released = false;
};

class GameUi {
public:
    // Starts a new set of commands and takes over the input the host fed since the last one.
    void begin_frame();
    void reset();
    void set_surface(const Vec2& pixels) { surface_ = pixels; }
    [[nodiscard]] Vec2 virtual_size() const { return ui_virtual_size(surface_); }
    void feed_input(const UiInput& input) { pending_ = input; }

    bool push(UiCommand command); // false when over budget
    // Records a button and returns true when it was clicked (pressed and released on it). A size of
    // 0 is derived from the label.
    bool button(UiCommand command);
    [[nodiscard]] const std::vector<UiCommand>& commands() const { return commands_; }

    // Renders the recorded commands (inside an ImGui frame). `font` may be null (current font).
    void render(ImDrawList& list, const Vec2& origin, const Vec2& size, ImFont* font) const;

private:
    struct Button {
        u64    id;
        UiRect rect;
    };
    std::vector<UiCommand> commands_;
    std::vector<Button>    buttons_;
    std::vector<Button>    previous_;
    Vec2                   surface_{ 1920.0f, 1080.0f };
    UiInput                pending_;
    UiInput                input_;
    u64                    active_ = 0; // the button the mouse went down on
    bool                   warned_ = false;
};

} // namespace aether::gameplay
