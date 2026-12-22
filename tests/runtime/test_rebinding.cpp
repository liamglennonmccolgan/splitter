// Rebinding controls in a running game: Lua's input.* functions, saved
// bindings, event routing, and the platformer's controls screen.
#include "PlatformerGame.hpp"
#include "TestUtil.hpp"

#include <splitter/ecs/World.hpp>
#include <splitter/runtime/Game.hpp>
#include <splitter/ui/Ui.hpp>

#include <SDL3/SDL.h>
#include <doctest/doctest.h>

#include <functional>
#include <string>
#include <utility>

using namespace splitter;

namespace {

/// Calls `step(frame)` before each fixed step and lets it send events.
template <typename Base> class Scripted final : public Base {
public:
    using Base::Base;
    std::function<void(Scripted&, int)> step;
    void send(const SDL_Event& event) { this->onPlatformEvent(event); }

protected:
    void onSimulate(float dt) override {
        if (step) {
            step(*this, ++m_frame);
        }
        Base::onSimulate(dt);
    }

private:
    int m_frame = 0;
};

template <typename Base>
void play(const std::string& assets, const std::string& saves, int frames,
          std::function<void(Scripted<Base>&, int)> step) {
    auto settings = GameSettings::load(assets);
    REQUIRE(settings.has_value());
    settings->saveDirectory = saves;
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = static_cast<std::uint64_t>(frames);
    Scripted<Base> game(config, *settings);
    game.step = std::move(step);
    CHECK(game.run() == 0);
    CHECK(game.scripts().errorCount() == 0);
}

void writeGame(const test::TempDir& dir) {
    dir.write("game.json", R"({"startScene": "scene.json", "input": "input.json"})");
    dir.write("input.json", R"({"actions": {"jump": ["Key:Space"], "fire": ["Mouse:Left"]}})");
    dir.write("menu.rml", R"(<rml><head><style>
        body { font-family: Inter; width: 100%; height: 100%; }
        #go { display: block; width: 100px; height: 50px; }
    </style></head><body><button id="go">Go</button></body></rml>)");
    dir.write("scene.json",
              R"({"entities": [{"name": "menu", "UiDocument": {"path": "menu.rml"}}]})");
}

} // namespace

TEST_CASE("Lua lists, changes, checks, and saves bindings, the next run loads them") {
    test::TempDir dir("rebind-lua");
    writeGame(dir);
    const std::string saves = dir.path() + "/saves";
    play<Game>(dir.path(), saves, 3, [](Scripted<Game>& game, int frame) {
        if (frame == 1) {
            CHECK(game.scripts().run(R"(
                local names = input.actions()
                assert(#names == 2 and names[1] == "fire" and names[2] == "jump")
                assert(input.bindings("jump")[1] == "Key:Space")
                assert(input.bindings("fly") == nil)
                assert(input.setBindings("jump", {"Key:K", "Pad:South"}))
                assert(not input.setBindings("fly", {"Key:K"}))
                assert(not pcall(input.setBindings, "jump", {"Key:Nope"}))
                assert(input.bindings("jump")[2] == "Pad:South")
                assert(input.usedBy("Key:K")[1] == "jump" and #input.usedBy("Key:Z") == 0)
                assert(input.label("Axis:LeftY-") == "Left stick up")
                assert(input.saveBindings())
                assert(#save.list() == 0) -- not one of the player's saves
                assert(input.setBindings("fire", {})) -- not saved
                assert(not pcall(input.capture, {}))
                input.capture({keyboard = true})
                assert(input.capturing() and input.captured() == nil)
            )"));
            game.input().setKey(Key::Period, true);
            CHECK(game.scripts().run(R"(
                assert(not input.capturing())
                assert(input.captured() == "Key:Period" and input.captured() == nil)
            )"));
        }
    });
    play<Game>(dir.path(), saves, 2, [](Scripted<Game>& game, int) {
        CHECK(game.scripts().run(R"(
            assert(input.bindings("jump")[1] == "Key:K")
            assert(input.bindings("fire")[1] == "Mouse:Left")
        )"));
    });
    // A damaged file is ignored rather than fatal.
    dir.write("saves/settings/bindings.json", "{oops");
    play<Game>(dir.path(), saves, 2, [](Scripted<Game>& game, int) {
        CHECK(game.scripts().run(R"(assert(input.bindings("jump")[1] == "Key:Space"))"));
    });
}

TEST_CASE("changed bindings survive a hot reload of the input map") {
    test::TempDir dir("rebind-reload");
    writeGame(dir);
    play<Game>(dir.path(), dir.path() + "/saves", 90, [&](Scripted<Game>& game, int frame) {
        if (frame == 2) {
            game.input().setBindings("jump", {*InputBinding::parse("Key:K")});
            dir.write("input.json", R"({"actions": {"jump": ["Key:W"], "fire": ["Key:F"]}})");
            dir.touchLater("input.json");
        } else if (frame == 85) {
            CHECK(game.input().actionMap().actions.at("jump").front().toString() == "Key:K");
            CHECK(game.input().actionMap().actions.at("fire").front().toString() == "Key:F");
            game.input().resetBindings();
            CHECK(game.input().actionMap().actions.at("jump").front().toString() == "Key:W");
        }
    });
}

TEST_CASE("a mouse press being captured does not reach the UI under it") {
    test::TempDir dir("rebind-ui");
    writeGame(dir);
    play<Game>(dir.path(), dir.path() + "/saves", 12, [](Scripted<Game>& game, int frame) {
        SDL_Event event{};
        if (frame == 5) {
            event.type = SDL_EVENT_MOUSE_MOTION;
            event.motion.x = event.motion.y = 10.0f;
            game.send(event);
        } else if (frame == 7 || frame == 9) {
            if (frame == 9) {
                game.input().beginCapture();
            }
            event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
            event.button.button = SDL_BUTTON_LEFT;
            event.button.x = event.button.y = 10.0f;
            game.send(event);
            // Over the button, the UI uses an ordinary press and hides it from the game.
            CHECK_FALSE(game.input().mouseDown(MouseButton::Left));
            CHECK(game.input().takeCaptured().has_value() == (frame == 9));
            event.type = SDL_EVENT_MOUSE_BUTTON_UP;
            game.send(event);
        }
    });
}

TEST_CASE("the platformer's controls screen rebinds, swaps, cancels, and restores") {
    test::TempDir dir("rebind-platformer");
    using Sample = Scripted<sample::PlatformerGame>;
    const auto click = [](Sample& game, const char* entity, const char* id) {
        CHECK(game.ui()->click(game.world().findByName(entity), id));
    };
    const auto first = [](Sample& game, const char* action) {
        return game.input().actionMap().actions.at(action).front().toString();
    };
    const auto visible = [](Sample& game, const char* entity) {
        return game.world().get<UiDocument>(game.world().findByName(entity))->visible;
    };
    const auto tap = [](Sample& game, Key key) {
        game.input().setKey(key, true);
        game.input().setKey(key, false);
    };
    play<sample::PlatformerGame>(
        test::sourceDir() + "/apps/platformer/assets", dir.path() + "/saves", 60,
        [&](Sample& game, int frame) {
            switch (frame) {
            case 3:
                tap(game, Key::Escape); // open the menu
                break;
            case 6:
                click(game, "menu", "controls");
                break;
            case 9:
                CHECK(visible(game, "controls"));
                CHECK_FALSE(visible(game, "menu"));
                click(game, "controls", "key-jump");
                break;
            case 12:
                CHECK(game.input().capturing());
                tap(game, Key::K);
                break;
            case 15:
                CHECK(first(game, "jump") == "Key:K");
                CHECK(game.ui()->rml(game.world().findByName("controls"), "key-jump") == "K");
                click(game, "controls", "key-left"); // take the key jump just got
                break;
            case 18:
                tap(game, Key::K);
                break;
            case 21:
                CHECK(first(game, "left") == "Key:K");
                CHECK(first(game, "jump") == "Key:A");
                click(game, "controls", "pad-jump");
                break;
            case 24:
                tap(game, Key::Escape); // cancels, and does not close the screen
                break;
            case 27:
                CHECK_FALSE(game.input().capturing());
                CHECK(visible(game, "controls"));
                click(game, "controls", "pad-quicksave"); // had no gamepad button
                break;
            case 30:
                game.input().setButton(GamepadButton::North, true);
                break;
            case 33:
                CHECK(game.input().actionMap().actions.at("quicksave").size() == 2);
                click(game, "controls", "defaults");
                break;
            case 36:
                CHECK(game.input().changedBindings().actions.empty());
                tap(game, Key::Escape);
                break;
            case 39:
                CHECK_FALSE(visible(game, "controls"));
                CHECK(visible(game, "menu"));
                break;
            default:
                break;
            }
        });
}
