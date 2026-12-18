#include "TestUtil.hpp"

#include <splitter/assets/AssetManager.hpp>
#include <splitter/ecs/Reflection.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/render/Components.hpp>
#include <splitter/render/Renderer2D.hpp>
#include <splitter/runtime/Game.hpp>
#include <splitter/ui/Ui.hpp>

#include <SDL3/SDL.h>
#include <doctest/doctest.h>

#include <algorithm>

using namespace splitter;

namespace {

constexpr const char* kMenu = R"(<rml>
<head>
    <link type="text/rcss" href="menu.rcss"/>
</head>
<body>
    <button id="play">Play</button>
    <p id="title">Hello</p>
    <input id="name" type="text" value="Ada"/>
</body>
</rml>)";

constexpr const char* kStyle = R"(
body { font-family: Inter; font-size: 20px; color: white; width: 100%; height: 100%;
       pointer-events: none; } /* a HUD: clicks pass through except on buttons */
#play { position: absolute; left: 0; top: 0; width: 100px; height: 50px; display: block;
        background-color: #336; pointer-events: auto; }
#title { position: absolute; left: 0; top: 100px; display: block; }
#name { position: absolute; left: 0; top: 200px; width: 200px; }
.big { font-size: 40px; }
)";

/// A headless renderer, a UI, and a world with one document entity.
struct UiFixture {
    test::TempDir dir;
    AssetManager assets;
    Renderer2D renderer;
    UiSystem ui;
    World world;
    Entity menu;

    UiFixture()
        : dir([] {
              test::TempDir d("ui");
              d.write("ui/menu.rml", kMenu);
              d.write("ui/menu.rcss", kStyle);
              return d;
          }()),
          assets(dir.path()), ui(assets, renderer) {
        registerUiComponents(world.registry());
        renderer.setHeadlessSize(800, 600);
        menu = world.create("menu");
        world.add<UiDocument>(menu, {"ui/menu.rml", true});
    }

    /// One frame: sync, lay out, draw.
    void frame() {
        ui.sync(world);
        ui.update();
        renderer.beginFrame({});
        ui.render(2000);
        renderer.endFrame();
    }

    [[nodiscard]] std::size_t uiCommands() const {
        const auto& commands = renderer.commands();
        return static_cast<std::size_t>(
            std::count_if(commands.begin(), commands.end(),
                          [](const DrawCommand& c) { return c.layer == 2000 && c.geometry >= 0; }));
    }
};

SDL_Event mouseEvent(SDL_EventType type, float x, float y) {
    SDL_Event e{};
    e.type = type;
    if (type == SDL_EVENT_MOUSE_MOTION) {
        e.motion.x = x;
        e.motion.y = y;
    } else {
        e.button.button = SDL_BUTTON_LEFT;
        e.button.x = x;
        e.button.y = y;
    }
    return e;
}

} // namespace

TEST_CASE("UI documents load from assets and draw as geometry") {
    UiFixture f;
    REQUIRE(f.ui.ready());
    f.frame();
    CHECK(f.ui.documentCount() == 1);
    CHECK(f.uiCommands() > 0);
    const DrawCommand& first =
        *std::find_if(f.renderer.commands().begin(), f.renderer.commands().end(),
                      [](const DrawCommand& c) { return c.geometry >= 0; });
    CHECK_FALSE(f.renderer.geometry()[static_cast<std::size_t>(first.geometry)].indices.empty());

    // Hidden documents draw nothing; removing the component closes the document.
    f.world.get<UiDocument>(f.menu)->visible = false;
    f.frame();
    CHECK(f.uiCommands() == 0);
    f.world.remove<UiDocument>(f.menu);
    f.frame();
    CHECK(f.ui.documentCount() == 0);
}

TEST_CASE("elements are changed by id: text, markup, classes, styles, form values") {
    UiFixture f;
    f.frame();
    CHECK(f.ui.setText(f.menu, "title", "Score <3 & more"));
    CHECK(f.ui.rml(f.menu, "title") == "Score &lt;3 &amp; more");
    CHECK(f.ui.setRml(f.menu, "title", "<b>Bold</b>"));
    CHECK(f.ui.rml(f.menu, "title") == "<b>Bold</b>");
    CHECK(f.ui.setClass(f.menu, "title", "big", true));
    CHECK(f.ui.setStyle(f.menu, "title", "color", "red"));
    CHECK_FALSE(f.ui.setStyle(f.menu, "title", "color", "not a colour"));
    CHECK(f.ui.setAttribute(f.menu, "title", "data-x", "1"));
    CHECK(f.ui.value(f.menu, "name") == "Ada");
    CHECK(f.ui.setValue(f.menu, "name", "Grace"));
    CHECK(f.ui.value(f.menu, "name") == "Grace");
    CHECK_FALSE(f.ui.value(f.menu, "title").has_value()); // not a form field
    CHECK_FALSE(f.ui.setText(f.menu, "missing", "x"));
    CHECK_FALSE(f.ui.setText(Entity{}, "title", "x"));
    f.frame();
}

TEST_CASE("pointer input clicks buttons and is reported as used") {
    UiFixture f;
    f.frame();
    // Over the button: the UI takes the input. Elsewhere: the game gets it.
    CHECK(f.ui.processEvent(mouseEvent(SDL_EVENT_MOUSE_MOTION, 20.0f, 20.0f)));
    CHECK(f.ui.pointerOverUi());
    f.ui.processEvent(mouseEvent(SDL_EVENT_MOUSE_BUTTON_DOWN, 20.0f, 20.0f));
    f.ui.processEvent(mouseEvent(SDL_EVENT_MOUSE_BUTTON_UP, 20.0f, 20.0f));
    const auto events = f.ui.takeEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].type == "click");
    CHECK(events[0].id == "play");
    CHECK(events[0].entity == f.menu);
    CHECK(f.ui.takeEvents().empty());

    CHECK_FALSE(f.ui.processEvent(mouseEvent(SDL_EVENT_MOUSE_MOTION, 700.0f, 500.0f)));
    CHECK_FALSE(f.ui.pointerOverUi());
}

TEST_CASE("documents reload when their markup or style sheet changes") {
    UiFixture f;
    f.frame();
    CHECK(f.ui.rml(f.menu, "title") == "Hello");
    f.dir.write("ui/menu.rml",
                std::string(kMenu).replace(std::string(kMenu).find("Hello"), 5, "Goodbye"));
    f.dir.touchLater("ui/menu.rml");
    f.assets.pollChanges();
    f.frame();
    CHECK(f.ui.rml(f.menu, "title") == "Goodbye");

    // A style sheet change reloads too (the document is reopened).
    f.ui.setText(f.menu, "title", "changed by script");
    f.dir.write("ui/menu.rcss", std::string(kStyle) + "p { color: red; }");
    f.dir.touchLater("ui/menu.rcss");
    f.assets.pollChanges();
    f.frame();
    CHECK(f.ui.rml(f.menu, "title") == "Goodbye");
}

TEST_CASE("Lua scripts drive documents and receive onUi events; time scale pauses") {
    test::TempDir dir("ui-game");
    dir.write("game.json", R"({"startScene": "scenes/main.json"})");
    dir.write("ui/menu.rml", kMenu);
    dir.write("ui/menu.rcss", kStyle);
    dir.write("scenes/main.json", R"({"entities": [
      {"name": "camera", "Transform2D": {}, "Camera2D": {}},
      {"name": "menu", "Transform2D": {}, "UiDocument": {"path": "ui/menu.rml"},
       "Script": {"path": "scripts/menu.lua"}}
    ]})");
    dir.write("scripts/menu.lua", R"(
local M = {}
function M:start()
    self.time = 0
    game.setTimeScale(0)
end
function M:update(dt)
    self.time = self.time + dt
    ui.setText(self.entity, "title", "time " .. self.time)
    world.set(self.entity, "Transform2D", {position = {y = self.time}})
end
function M:onUi(event)
    if event.type == "click" and event.id == "play" then
        world.set(self.entity, "Transform2D", {position = {x = 7}})
        game.setTimeScale(1)
    end
end
return M
)");

    // Clicks "play" once the document is up.
    class Clicker final : public GameTool {
    public:
        void onFrame(Game& game, double /*delta*/) override {
            if (++m_frames == 5) {
                CHECK(game.ui()->click(game.world().findByName("menu"), "play"));
            }
        }

    private:
        int m_frames = 0;
    };

    const auto settings = GameSettings::load(dir.path());
    REQUIRE(settings.has_value());
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = 10;
    Game game(config, *settings);
    game.addTool(std::make_unique<Clicker>());
    CHECK(game.run() == 0);

    const Vec2 p = game.world().get<Transform2D>(game.world().findByName("menu"))->position;
    CHECK(p.x == doctest::Approx(7.0f)); // onUi ran
    CHECK(game.timeScale() == doctest::Approx(1.0f));
    // Paused until the click, so less time passed than frames ran.
    CHECK(p.y > 0.0f);
    CHECK(p.y < 9.0f / 60.0f);
}

TEST_CASE("overlays show built-in documents above scenes, outside any world") {
    UiFixture f;
    f.ui.setBuiltinFile("splitter/panel.rml", R"(<rml><body><p id="msg">One</p>
        <button id="ok" style="display: block; width: 100px; height: 40px;">OK</button></body></rml>)");
    const Entity overlay = f.ui.showOverlay("splitter/panel.rml");
    CHECK(overlay.valid());
    CHECK_FALSE(f.world.alive(overlay));
    CHECK(f.ui.overlayVisible("splitter/panel.rml"));
    CHECK(f.ui.rml(overlay, "msg") == "One");
    CHECK(f.ui.showOverlay("splitter/panel.rml") == overlay); // same document again

    // A world without UiDocuments keeps it open; replacing its file reloads it.
    f.world.destroy(f.menu);
    f.frame();
    CHECK(f.ui.overlayVisible("splitter/panel.rml"));
    f.ui.setBuiltinFile("splitter/panel.rml", R"(<rml><body><p id="msg">Two</p></body></rml>)");
    f.frame();
    CHECK(f.ui.rml(overlay, "msg") == "Two");

    f.ui.setBuiltinFile("splitter/panel.rml", R"(<rml><body><p id="msg">Two</p>
        <button id="ok" style="display: block; width: 100px; height: 40px;">OK</button></body></rml>)");
    f.frame();
    CHECK(f.ui.click(overlay, "ok"));
    const auto events = f.ui.takeEvents();
    REQUIRE(events.size() == 1);
    CHECK(events[0].entity == overlay);
    CHECK(events[0].id == "ok");

    f.ui.showOverlay("splitter/panel.rml", false);
    CHECK_FALSE(f.ui.overlayVisible("splitter/panel.rml"));
    CHECK_FALSE(f.ui.overlayVisible("splitter/other.rml"));
}
