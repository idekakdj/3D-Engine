// test_mouse_capture.cpp — when a game's mouse request takes effect (mouse_capture.h).
#include "aether/gameplay/mouse_capture.h"

#include <doctest/doctest.h>

using aether::gameplay::MouseCapture;

TEST_CASE("player: captures at once, loses it with focus, a click takes it back") {
    MouseCapture c;
    c.update(true, false);
    CHECK_FALSE(c.active()); // not asked for
    c.request(true);
    CHECK(c.active());
    c.update(false, false);
    CHECK_FALSE(c.active());
    c.update(true, false); // focus alone is not enough
    CHECK_FALSE(c.active());
    c.update(true, true);
    CHECK(c.active());
    c.request(false);
    CHECK_FALSE(c.active());
}

TEST_CASE("player: a window that starts unfocused captures when focus first arrives") {
    MouseCapture c;
    c.request(true);
    c.update(false, false);
    CHECK_FALSE(c.active());
    c.update(true, false);
    CHECK(c.active());
}

TEST_CASE("editor: only engage() hands over the mouse") {
    MouseCapture c;
    c.set_manual(true);
    c.request(true);
    c.update(true, true);
    CHECK_FALSE(c.active()); // a click outside the Viewport does nothing
    c.engage();
    CHECK(c.active());
    c.disengage(); // Esc
    CHECK_FALSE(c.active());
    CHECK(c.requested());
    c.engage();
    c.update(false, false);
    c.update(true, true);
    CHECK_FALSE(c.active()); // focus loss: a Viewport click is needed again
    c.engage();
    c.reset(); // Stop
    CHECK_FALSE(c.requested());
    CHECK_FALSE(c.engaged());
}
