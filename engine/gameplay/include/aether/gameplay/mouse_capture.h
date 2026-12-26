// aether/gameplay/mouse_capture.h — who gets the mouse. A game asks for it (request); the host
// decides when the request may take effect (engaged). The window captures while both hold and it
// has focus. Pure state, no window access: GameSubsystem applies active() to the Window.
//
// Player: engaged from the start, lost with window focus, regained by a click. Esc belongs to
// the game. Editor (manual): engaged only by a click in the Viewport while playing; Esc, focus
// loss, Pause and Stop disengage.
//
// Thread-affinity: main thread only.
#pragma once

namespace aether::gameplay {

class MouseCapture {
public:
    void               request(bool captured) { requested_ = captured; }
    [[nodiscard]] bool requested() const { return requested_; }

    // Manual hosts (the editor) engage() themselves; otherwise a click does it.
    void set_manual(bool manual) {
        manual_  = manual;
        engaged_ = !manual;
    }
    void               engage() { engaged_ = true; }
    void               disengage() { engaged_ = false; }
    [[nodiscard]] bool engaged() const { return engaged_; }

    // Once per frame with the window's focus and whether a mouse button was just pressed.
    void update(bool focused, bool clicked) {
        if (focused_ && !focused) {
            engaged_ = false;
        } else if (focused && clicked && !manual_) {
            engaged_ = true;
        }
        focused_ = focused;
    }
    // Forget the request (a new scene, Play, Stop).
    void reset() {
        requested_ = false;
        engaged_   = !manual_;
    }

    [[nodiscard]] bool active() const { return requested_ && engaged_ && focused_; }

private:
    bool requested_ = false;
    bool engaged_   = true;
    bool manual_    = false;
    bool focused_   = false;
};

} // namespace aether::gameplay
