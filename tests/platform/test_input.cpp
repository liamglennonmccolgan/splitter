#include <splitter/platform/Input.hpp>

#include <SDL3/SDL.h>
#include <doctest/doctest.h>

using namespace splitter;

namespace {
Input withMap(const char* json) {
    Input input;
    auto map = ActionMap::fromJson(json);
    REQUIRE(map.has_value());
    input.setActionMap(std::move(*map));
    return input;
}
} // namespace

TEST_CASE("input bindings parse and print the same text") {
    for (const char* text :
         {"Key:Space", "Key:A", "Key:0", "Pad:South", "Axis:LeftX-", "Axis:RightTrigger+"}) {
        const auto binding = InputBinding::parse(text);
        REQUIRE(binding.has_value());
        CHECK(binding->toString() == text);
    }
    CHECK_FALSE(InputBinding::parse("Key:Nope").has_value());
    CHECK_FALSE(InputBinding::parse("Axis:LeftX").has_value());
    CHECK_FALSE(InputBinding::parse("Space").has_value());
}

TEST_CASE("SDL right and middle clicks trigger distinct named mouse actions") {
    Input input = withMap(R"({"actions": {"order": ["Mouse:Right"], "pan": ["Mouse:Middle"]}})");
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    event.button.button = SDL_BUTTON_RIGHT;
    input.handleEvent(event);
    CHECK(input.actionPressed("order"));
    CHECK_FALSE(input.actionDown("pan"));
    event.type = SDL_EVENT_MOUSE_BUTTON_UP;
    input.handleEvent(event);
    CHECK(input.actionReleased("order"));
    input.endStep();
    event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    event.button.button = SDL_BUTTON_MIDDLE;
    input.handleEvent(event);
    CHECK(input.actionPressed("pan"));
    CHECK_FALSE(input.actionDown("order"));
}

TEST_CASE("action maps report bad bindings") {
    std::string error;
    CHECK_FALSE(ActionMap::fromJson(R"({"actions": {"jump": ["Key:Spcae"]}})", &error));
    CHECK(error.find("Spcae") != std::string::npos);
    CHECK_FALSE(ActionMap::fromJson(R"({"jump": []})", &error));
}

TEST_CASE("pressed edges last until the end of the simulation step") {
    Input input = withMap(R"({"actions": {"jump": ["Key:Space", "Pad:South"]}})");

    input.setKey(Key::Space, true);
    CHECK(input.actionDown("jump"));
    CHECK(input.actionPressed("jump"));
    // A frame with no simulation step does not clear the edge...
    CHECK(input.actionPressed("jump"));
    // ...but the end of a step does.
    input.endStep();
    CHECK(input.actionDown("jump"));
    CHECK_FALSE(input.actionPressed("jump"));

    input.setKey(Key::Space, false);
    CHECK(input.actionReleased("jump"));
    CHECK_FALSE(input.actionDown("jump"));

    input.setButton(GamepadButton::South, true);
    CHECK(input.actionPressed("jump"));
    CHECK_FALSE(input.actionDown("unknown-action"));
}

TEST_CASE("action axes combine keys and sticks with a dead zone") {
    Input input = withMap(R"({"actions": {
        "left": ["Key:A", "Axis:LeftX-"], "right": ["Key:D", "Axis:LeftX+"]}})");
    CHECK(input.actionAxis("left", "right") == 0.0f);
    input.setKey(Key::D, true);
    CHECK(input.actionAxis("left", "right") == 1.0f);
    input.setKey(Key::A, true);
    CHECK(input.actionAxis("left", "right") == 0.0f);
    input.releaseAll();

    input.setAxis(GamepadAxis::LeftX, -0.1f); // inside the dead zone
    CHECK(input.actionAxis("left", "right") == 0.0f);
    input.setAxis(GamepadAxis::LeftX, -1.0f);
    CHECK(input.actionAxis("left", "right") == doctest::Approx(-1.0f));
}

TEST_CASE("mouse buttons bind to actions; motion and wheel last one step") {
    Input input;
    std::string error;
    auto map = ActionMap::fromJson(
        R"({"actions": {"select": ["Mouse:Left"], "order": ["Mouse:Right"]}})", &error);
    REQUIRE_MESSAGE(map.has_value(), error);
    CHECK(map->actions["select"][0].toString() == "Mouse:Left");
    input.setActionMap(std::move(*map));

    input.setMouseButton(MouseButton::Left, true);
    input.setMousePosition({100.0f, 50.0f});
    input.addMouseMotion({3.0f, -2.0f});
    input.addMouseMotion({1.0f, 0.0f});
    input.addWheel(1.0f);
    CHECK(input.actionPressed("select"));
    CHECK(input.actionDown("select"));
    CHECK_FALSE(input.actionDown("order"));
    CHECK(input.mouseDelta() == Vec2{4.0f, -2.0f});
    CHECK(input.wheel() == 1.0f);

    input.endStep();
    CHECK_FALSE(input.actionPressed("select"));
    CHECK(input.actionDown("select"));
    CHECK(input.mouseDelta() == Vec2{});
    CHECK(input.wheel() == 0.0f);
    CHECK(input.mousePosition() == Vec2{100.0f, 50.0f});

    input.setMouseButton(MouseButton::Left, false);
    CHECK(input.actionReleased("select"));
    CHECK_FALSE(InputBinding::parse("Mouse:Thumb").has_value());
}

TEST_CASE("the pointer is inside after mouse motion and outside after it leaves") {
    Input input;
    CHECK_FALSE(input.pointerInside());
    SDL_Event enter{};
    enter.type = SDL_EVENT_WINDOW_MOUSE_ENTER;
    input.handleEvent(enter);
    CHECK_FALSE(input.pointerInside()); // position still unknown
    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.x = 10.0f;
    input.handleEvent(motion);
    CHECK(input.pointerInside());
    SDL_Event leave{};
    leave.type = SDL_EVENT_WINDOW_MOUSE_LEAVE;
    input.handleEvent(leave);
    CHECK_FALSE(input.pointerInside());
    input.setPointerInside(true);
    CHECK(input.pointerInside());
}
