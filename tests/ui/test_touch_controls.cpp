// Fingers on on-screen controls, on the UI, and on the game itself.
#include <splitter/ecs/Reflection.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/platform/Input.hpp>
#include <splitter/ui/TouchControls.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <string>
#include <vector>

using namespace splitter;

namespace {

/// A 1280 x 720 screen with a notch of 80 on the left.
struct Screen {
    World world;
    Input input;
    TouchControls touch{input};
    double time = 0.0;

    Screen() {
        registerTouchComponents(world.registry());
        touch.setScreen({80.0f, 0.0f, 1200.0f, 720.0f}, {1280.0f, 720.0f});
        ActionMap map;
        map.actions["select"].push_back(*InputBinding::parse("Mouse:Left"));
        map.actions["order"].push_back(*InputBinding::parse("Mouse:Right"));
        input.setActionMap(map);
    }
    void down(std::uint64_t id, Vec2 at) { touch.fingerDown(world, id, at, time); }
    void move(std::uint64_t id, Vec2 at) { touch.fingerMove(world, id, at, time); }
    void up(std::uint64_t id, Vec2 at) { touch.fingerUp(world, id, at, time); }
    void wait(double seconds) {
        time += seconds;
        touch.update(world, time);
    }
};

} // namespace

TEST_CASE("a touch button holds its action down, and a finger can slide to the next one") {
    Screen s;
    TouchButton jump;
    jump.action = "jump";
    jump.offset = {-100.0f, -100.0f}; // at 1180, 620
    s.world.add<TouchButton>(s.world.create(), jump);
    TouchButton fire;
    fire.action = "fire";
    fire.offset = {-100.0f, -250.0f}; // at 1180, 470
    const Entity fireButton = s.world.create();
    s.world.add<TouchButton>(fireButton, fire);

    s.down(1, {1190.0f, 610.0f});
    CHECK(s.input.actionPressed("jump"));
    CHECK_FALSE(s.input.actionDown("select")); // the game below does not see the finger
    s.input.endStep();
    s.move(1, {1180.0f, 480.0f});
    CHECK(s.input.actionReleased("jump"));
    CHECK(s.input.actionPressed("fire"));

    // A second finger presses the other at the same time.
    s.down(2, {1180.0f, 620.0f});
    CHECK(s.input.actionDown("jump"));
    CHECK(s.input.actionDown("fire"));
    s.up(1, {1180.0f, 480.0f});
    CHECK_FALSE(s.input.actionDown("fire"));
    CHECK(s.input.actionDown("jump"));
    s.up(2, {1180.0f, 620.0f});
    CHECK_FALSE(s.input.actionDown("jump"));

    // A button that is hidden or destroyed under the finger lets go.
    s.down(1, {1180.0f, 470.0f});
    CHECK(s.input.actionDown("fire"));
    s.world.get<TouchButton>(fireButton)->visible = false;
    s.wait(0.02);
    CHECK_FALSE(s.input.actionDown("fire"));
    s.up(1, {1180.0f, 470.0f});
    s.world.get<TouchButton>(fireButton)->visible = true;
    s.down(1, {1180.0f, 470.0f});
    s.world.destroy(fireButton);
    s.wait(0.02);
    CHECK_FALSE(s.input.actionDown("fire"));
}

TEST_CASE("a touch stick moves to the thumb and pushes actions by how far it goes") {
    Screen s;
    TouchStick stick; // at 80 + 150, 720 - 150
    stick.left = "left";
    stick.right = "right";
    stick.up = "up";
    stick.down = "down";
    stick.pushed = "sprint";
    s.world.add<TouchStick>(s.world.create(), stick);

    s.down(1, {300.0f, 600.0f}); // beside the middle: that is the middle now
    CHECK(s.input.actionAxis("left", "right") == 0.0f);
    s.move(1, {304.0f, 600.0f}); // the thumb is never quite still
    CHECK(s.input.actionAxis("left", "right") == 0.0f);
    s.move(1, {340.0f, 600.0f});
    const float half = s.input.actionAxis("left", "right");
    CHECK(half > 0.3f);
    CHECK(half < 0.6f);
    CHECK(s.input.actionAxis("down", "up") == 0.0f);
    s.move(1, {300.0f, 520.0f});
    CHECK(s.input.actionAxis("left", "right") == doctest::Approx(0.0f));
    CHECK(s.input.actionAxis("down", "up") == doctest::Approx(1.0f));
    CHECK_FALSE(s.input.actionDown("sprint"));
    s.move(1, {300.0f, 480.0f});
    CHECK(s.input.actionDown("sprint"));
    s.touch.cancel(); // a phone call
    CHECK(s.input.actionAxis("down", "up") == 0.0f);
    CHECK_FALSE(s.input.actionDown("sprint"));
    CHECK(s.touch.fingerCount() == 0);
}

TEST_CASE("dragging in a look area moves the mouse, and a tap there can press an action") {
    Screen s;
    TouchLook look;
    look.sensitivity = 2.0f;
    look.tap = "use";
    s.world.add<TouchLook>(s.world.create(), look);

    s.down(1, {800.0f, 300.0f});
    s.move(1, {830.0f, 290.0f});
    CHECK(s.input.mouseDelta() == Vec2{60.0f, -20.0f});
    s.wait(0.1);
    s.up(1, {830.0f, 290.0f});
    CHECK_FALSE(s.input.actionPressed("use"));
    s.down(1, {800.0f, 300.0f});
    s.wait(0.1);
    s.up(1, {801.0f, 300.0f});
    CHECK(s.input.actionPressed("use"));
    CHECK_FALSE(s.input.actionDown("use"));
    CHECK_FALSE(s.input.actionDown("select"));
}

TEST_CASE("one finger is the left mouse button") {
    Screen s;
    SUBCASE("a tap clicks where it came down, even when it shakes") {
        s.down(1, {500.0f, 300.0f});
        CHECK_FALSE(s.input.actionDown("select")); // a second finger may come
        s.move(1, {504.0f, 303.0f});
        s.up(1, {504.0f, 303.0f});
        CHECK(s.input.actionPressed("select"));
        CHECK(s.input.actionReleased("select"));
        CHECK(s.input.mousePosition() == Vec2{500.0f, 300.0f});
    }
    SUBCASE("holding presses it after a moment") {
        s.down(1, {500.0f, 300.0f});
        s.wait(0.05);
        CHECK_FALSE(s.input.actionDown("select"));
        s.wait(0.06);
        CHECK(s.input.actionDown("select"));
        s.move(1, {505.0f, 300.0f});
        s.wait(0.0);
        CHECK(s.input.mousePosition() == Vec2{500.0f, 300.0f});
        s.move(1, {560.0f, 340.0f});
        CHECK(s.input.mousePosition() == Vec2{560.0f, 340.0f});
        s.up(1, {560.0f, 340.0f});
        CHECK_FALSE(s.input.actionDown("select"));
        CHECK_FALSE(s.input.pointerInside());
    }
    SUBCASE("dragging presses it at once, and drags") {
        s.down(1, {500.0f, 300.0f});
        s.move(1, {540.0f, 300.0f});
        s.move(1, {550.0f, 300.0f});
        CHECK(s.input.actionDown("select"));
        CHECK(s.input.mousePosition() == Vec2{500.0f, 300.0f}); // where the game sees it start
        s.wait(0.0);
        CHECK(s.input.mousePosition() == Vec2{550.0f, 300.0f});
        CHECK(s.input.mouseDelta() == Vec2{50.0f, 0.0f});
        // Another finger on the game does nothing while it lasts.
        s.down(2, {900.0f, 300.0f});
        s.move(2, {700.0f, 300.0f});
        s.wait(0.0);
        CHECK(s.input.mousePosition() == Vec2{550.0f, 300.0f});
        CHECK(s.input.wheel() == 0.0f);
    }
}

TEST_CASE("two fingers pinch, drag, turn, and tap") {
    Screen s;
    s.down(1, {500.0f, 300.0f});
    s.wait(0.03);
    s.down(2, {700.0f, 300.0f});
    SUBCASE("a tap is the right button, between them") {
        s.wait(0.05);
        s.up(1, {500.0f, 300.0f});
        s.up(2, {700.0f, 300.0f});
        CHECK(s.input.actionPressed("order"));
        CHECK_FALSE(s.input.actionPressed("select"));
        CHECK(s.input.mousePosition() == Vec2{600.0f, 300.0f});
    }
    SUBCASE("moving apart zooms in, and nothing else") {
        s.move(1, {450.0f, 300.0f});
        s.move(2, {750.0f, 300.0f});
        s.wait(0.0);
        CHECK(s.input.wheel() == doctest::Approx(4.25f).epsilon(0.01)); // 1.1 ^ 4.25 = 1.5
        CHECK(std::abs(s.input.pan().x) < 0.01f);
        CHECK(s.input.twist() == 0.0f);
    }
    SUBCASE("moving together drags") {
        s.move(1, {500.0f, 350.0f});
        s.move(2, {700.0f, 350.0f});
        s.wait(0.0);
        CHECK(s.input.pan().y == doctest::Approx(50.0f));
        CHECK(std::abs(s.input.wheel()) < 0.01f);
        CHECK(std::abs(s.input.twist()) < 0.01f);
    }
    SUBCASE("turning counter-clockwise twists") {
        for (int i = 1; i <= 30; ++i) {
            const float a = 0.02f * static_cast<float>(i);
            const Vec2 d{std::cos(a) * 100.0f, -std::sin(a) * 100.0f};
            s.move(1, Vec2{600.0f, 300.0f} - d);
            s.move(2, Vec2{600.0f, 300.0f} + d);
            s.wait(0.0);
        }
        CHECK(s.input.twist() > 0.35f); // 0.6, less the start that could be a pinch
        CHECK(s.input.twist() < 0.6f);
    }
    s.up(1, {500.0f, 300.0f});
    s.up(2, {700.0f, 300.0f});
    s.wait(0.5);
    CHECK_FALSE(s.input.actionDown("select"));
    CHECK_FALSE(s.input.actionDown("order"));
}

TEST_CASE("documents get the fingers that come down on them, one at a time") {
    Screen s;
    TouchButton button;
    button.action = "jump";
    button.offset = {-100.0f, -100.0f};
    s.world.add<TouchButton>(s.world.create(), button);
    std::vector<std::string> log;
    bool menu = true;
    s.touch.setUi({[&](Vec2) { return menu; },
                   [&](TouchControls::Phase phase, std::uint64_t finger, Vec2) {
                       log.push_back(std::to_string(static_cast<int>(phase)) + ":" +
                                     std::to_string(finger));
                   }});
    s.down(1, {1180.0f, 620.0f}); // the menu lies over the button
    s.down(2, {500.0f, 300.0f});
    menu = false; // it closed: the finger is still the menu's until it lifts
    s.move(1, {1180.0f, 600.0f});
    s.up(2, {500.0f, 300.0f});
    s.up(1, {1180.0f, 600.0f});
    CHECK(log == std::vector<std::string>{"0:1", "1:1", "1:1", "2:1"});
    CHECK_FALSE(s.input.actionPressed("jump"));
    CHECK_FALSE(s.input.actionPressed("select"));
    menu = true;
    s.down(3, {500.0f, 300.0f});
    s.touch.cancel();
    CHECK(log.back() == "3:3");
}
