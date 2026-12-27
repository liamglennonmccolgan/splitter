// Touch screens and interface scaling in running games, with the events SDL sends.
#include "PlatformerGame.hpp"
#include "RtsGame.hpp"
#include "TestUtil.hpp"

#include <splitter/camera/CameraRigs.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/kits/rts/Rts.hpp>
#include <splitter/nav/Navigation.hpp>
#include <splitter/platform/Input.hpp>
#include <splitter/render/Components3D.hpp>
#include <splitter/runtime/Game.hpp>
#include <splitter/script/ScriptEngine.hpp>
#include <splitter/ui/TouchControls.hpp>
#include <splitter/ui/Ui.hpp>

#include <SDL3/SDL.h>
#include <doctest/doctest.h>

#include <functional>
#include <string>
#include <utility>

using namespace splitter;

namespace {

/// Runs `step` before each step of the simulation, counting from 1.
template <typename Base> class Scripted final : public Base {
public:
    using Base::Base;
    std::function<void(Scripted&, int)> step;

    /// A finger at a point in interface pixels.
    void finger(Uint32 type, Vec2 at, SDL_FingerID id = 1) {
        SDL_Event event{};
        event.type = type;
        event.tfinger.touchID = 7;
        event.tfinger.fingerID = id;
        event.tfinger.x = at.x / this->uiSize().x;
        event.tfinger.y = at.y / this->uiSize().y;
        this->onPlatformEvent(event);
    }
    void key(SDL_Scancode code) {
        for (const bool down : {true, false}) {
            SDL_Event event{};
            event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
            event.key.scancode = code;
            event.key.down = down;
            this->onPlatformEvent(event);
        }
    }
    void send(const SDL_Event& event) { this->onPlatformEvent(event); }
    void suspend() { this->onSuspend(); }

protected:
    void onSimulate(float dt) override {
        step(*this, ++m_step);
        Base::onSimulate(dt);
    }

private:
    int m_step = 0;
};

template <typename Base>
void play(const std::string& assets, int frames, std::function<void(Scripted<Base>&, int)> step) {
    auto settings = GameSettings::load(assets);
    REQUIRE(settings.has_value());
    settings->hotReload = false;
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = static_cast<std::uint64_t>(frames);
    Scripted<Base> game(config, *settings);
    game.step = std::move(step);
    CHECK(game.run() == 0);
    CHECK(game.scripts().errorCount() == 0);
}

std::string samples(const char* name) {
    return test::sourceDir() + "/apps/" + name + "/assets";
}

} // namespace

TEST_CASE("the platformer plays by touch, and Back and leaving the app open its menu") {
    float start = 0.0f;
    float highest = 0.0f;
    using Game = Scripted<sample::PlatformerGame>;
    play<sample::PlatformerGame>(samples("platformer"), 260, [&](Game& game, int step) {
        World& world = game.world();
        const auto menuOpen = [&] {
            return world.get<UiDocument>(world.findByName("menu"))->visible;
        };
        const Vec2 player = world.get<Transform2D>(world.findByName("player"))->position;
        if (step == 30) {
            CHECK_FALSE(game.touchShown());
            start = player.x;
            highest = player.y;
            game.finger(SDL_EVENT_FINGER_DOWN, {150.0f, 570.0f});
            game.finger(SDL_EVENT_FINGER_MOTION, {230.0f, 570.0f});
            CHECK(game.touchShown());
        } else if (step == 60) {
            CHECK(player.x > start + 1.0f);
            game.finger(SDL_EVENT_FINGER_DOWN, {1150.0f, 590.0f}, 2);
        } else if (step > 60 && step < 90) {
            highest = std::max(highest, player.y);
        } else if (step == 90) {
            CHECK(highest > 2.0f);
            game.finger(SDL_EVENT_FINGER_UP, {1150.0f, 590.0f}, 2);
            game.finger(SDL_EVENT_FINGER_UP, {230.0f, 570.0f});
            CHECK_FALSE(game.input().actionDown("right"));
            game.finger(SDL_EVENT_FINGER_DOWN, {1228.0f, 52.0f}); // the menu button
            game.finger(SDL_EVENT_FINGER_UP, {1228.0f, 52.0f});
        } else if (step == 100) {
            CHECK(menuOpen());
            game.finger(SDL_EVENT_FINGER_DOWN, {640.0f, 185.0f}); // Resume
        } else if (step == 102) {
            game.finger(SDL_EVENT_FINGER_UP, {640.0f, 185.0f});
        } else if (step == 110) {
            CHECK_FALSE(menuOpen());
            game.key(SDL_SCANCODE_AC_BACK);
        } else if (step == 115) {
            CHECK(menuOpen());
            game.key(SDL_SCANCODE_AC_BACK);
        } else if (step == 120) {
            CHECK_FALSE(menuOpen());
            game.finger(SDL_EVENT_FINGER_DOWN, {150.0f, 570.0f});
            game.finger(SDL_EVENT_FINGER_MOTION, {230.0f, 570.0f});
            game.suspend();
            CHECK(menuOpen());
            CHECK_FALSE(game.input().actionDown("right"));
            CHECK(game.touch().fingerCount() == 0);
        }
    });
}

TEST_CASE("the RTS plays by touch: a box, an order, and two fingers for the camera") {
    using Game = Scripted<sample::RtsGame>;
    float distance = 0.0f;
    play<sample::RtsGame>(samples("rts"), 60, [&](Game& game, int step) {
        World& world = game.world();
        const auto selected = [&] { return rts::selected(world, "player").size(); };
        if (step == 10) {
            game.finger(SDL_EVENT_FINGER_DOWN, {20.0f, 300.0f});
            game.finger(SDL_EVENT_FINGER_MOTION, {100.0f, 400.0f});
        } else if (step == 14) {
            game.finger(SDL_EVENT_FINGER_MOTION, {500.0f, 660.0f});
        } else if (step == 18) {
            game.finger(SDL_EVENT_FINGER_UP, {500.0f, 660.0f});
        } else if (step == 22) {
            CHECK(selected() > 100);
            CHECK(selected() <= 120);
            game.finger(SDL_EVENT_FINGER_DOWN, {640.0f, 600.0f}); // the ground
            game.finger(SDL_EVENT_FINGER_UP, {640.0f, 600.0f});
        } else if (step == 26) {
            CHECK(selected() > 100); // still
            int moving = 0;
            world.each<NavAgent>([&](Entity, NavAgent& a) { moving += a.moving ? 1 : 0; });
            CHECK(moving > 100);
            distance = world.get<RtsCamera>(world.findByName("camera"))->distance;
            game.finger(SDL_EVENT_FINGER_DOWN, {500.0f, 300.0f}, 1);
            game.finger(SDL_EVENT_FINGER_DOWN, {700.0f, 300.0f}, 2);
            game.finger(SDL_EVENT_FINGER_MOTION, {400.0f, 300.0f}, 1);
            game.finger(SDL_EVENT_FINGER_MOTION, {800.0f, 300.0f}, 2);
        } else if (step == 30) {
            CHECK(world.get<RtsCamera>(world.findByName("camera"))->distance < distance * 0.8f);
        }
    });
}

TEST_CASE("everything scripts see is in interface pixels, whatever the screen") {
    test::TempDir dir("touch_scale");
    dir.write("game.json", R"({"window": {"width": 1600, "height": 900}, "graphics": "3d",
                               "uiScale": 2, "startScene": "scene.json"})");
    dir.write("scene.json", R"({"entities": [
        {"name": "camera", "Transform3D": {"position": {"x": 0, "y": 5, "z": 5},
                                           "rotation": {"x": -45, "y": 0, "z": 0}},
         "Camera3D": {}},
        {"name": "test", "Script": {"path": "test.lua"}}]})");
    dir.write("test.lua", R"(
        local T = {}
        local function near(a, b) assert(math.abs(a - b) < 0.6, a .. " is not " .. b) end
        function T:update(dt)
            self.steps = (self.steps or 0) + 1
            if self.steps < 3 then return end
            local w, h = ui.size()
            near(w, 800) near(h, 450)
            local x, y, sw, sh = ui.safeArea()
            near(x, 0) near(y, 0) near(sw, 800) near(sh, 450)
            local px, py = camera.toScreen({x = 0, y = 0, z = 0})
            near(px, 400) near(py, 225)
            local p = camera.pickGround(400, 225, 0)
            near(p.x, 0) near(p.z, 0)
            local mx, my = input.mouse()
            near(mx, 300) near(my, 200)
            assert(input.device() == "keyboard")
            input.setAction("go", 1)
            assert(input.down("go"))
            SEEN = true
        end
        return T)");
    bool seen = false;
    play<Game>(dir.path(), 10, [&](Scripted<Game>& game, int step) {
        if (step == 1) {
            SDL_Event event{};
            event.type = SDL_EVENT_MOUSE_MOTION;
            event.motion.x = 600.0f; // pixels
            event.motion.y = 400.0f;
            game.send(event);
        }
        if (step == 9) {
            seen = game.scripts().run("assert(SEEN)");
        }
    });
    CHECK(seen);
}

TEST_CASE("game.json's uiScale is a word or a number") {
    test::TempDir dir("ui_scale");
    const auto load = [&](const std::string& value, std::string* error = nullptr) {
        dir.write("game.json", R"({"uiScale": )" + value + "}");
        return GameSettings::load(dir.path(), error);
    };
    CHECK(load("\"auto\"")->uiScaling == GameSettings::UiScaling::Auto);
    CHECK(load("\"fit\"")->uiScaling == GameSettings::UiScaling::Fit);
    CHECK(load("1.5")->uiScaling == GameSettings::UiScaling::Fixed);
    CHECK(load("1.5")->uiScale == doctest::Approx(1.5f));
    std::string error;
    CHECK_FALSE(load("\"big\"", &error));
    CHECK(error.find("uiScale") != std::string::npos);
    CHECK_FALSE(load("0"));
}
