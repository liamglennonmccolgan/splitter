#include "TestUtil.hpp"
#include "render/TextDirection.hpp"

#include <splitter/assets/AssetManager.hpp>
#include <splitter/ecs/Reflection.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/platform/FileSystem.hpp>
#include <splitter/render/Components.hpp>
#include <splitter/render/Components3D.hpp>
#include <splitter/render/Renderer2D.hpp>
#include <splitter/render/Text.hpp>
#include <splitter/render/Texture.hpp>
#include <splitter/runtime/Game.hpp>

#include <doctest/doctest.h>

#include <algorithm>

using namespace splitter;

namespace {

/// A headless renderer and a text renderer drawing through it.
struct TextFixture {
    AssetManager assets;
    Renderer2D renderer;
    TextRenderer text;

    explicit TextFixture(const std::string& root = ".") : assets(root), text(assets, renderer) {
        renderer.setHeadlessSize(800, 600);
    }
};

TextStyle sized(float size) {
    TextStyle style;
    style.size = size;
    return style;
}

const DrawCommand* onLayer(const Renderer2D& renderer, int layer) {
    const auto& commands = renderer.commands();
    const auto it = std::find_if(commands.begin(), commands.end(),
                                 [layer](const DrawCommand& c) { return c.layer == layer; });
    return it != commands.end() ? &*it : nullptr;
}

} // namespace

TEST_CASE("the built-in font measures text headless") {
    TextFixture f;
    const Vec2 hello = f.text.measure("Hello", sized(24.0f));
    CHECK(hello.x > 30.0f);
    CHECK(hello.y >= 20.0f);
    CHECK(hello.y <= 40.0f);

    const Vec2 longer = f.text.measure("Hello, world", sized(24.0f));
    CHECK(longer.x > hello.x);
    CHECK(longer.y == doctest::Approx(hello.y));

    // Twice the size is about twice as big.
    const Vec2 big = f.text.measure("Hello", sized(48.0f));
    CHECK(big.x == doctest::Approx(hello.x * 2.0f).epsilon(0.15));

    // Accents and symbols outside ASCII shape without trouble.
    CHECK(f.text.measure("Café déjà vu", sized(24.0f)).x > 0.0f);
    CHECK(f.text.measure("", sized(24.0f)) == Vec2{});
}

TEST_CASE("wrapped text is narrower and taller") {
    TextFixture f;
    const std::string line = "The quick brown fox jumps over the lazy dog";
    const Vec2 one = f.text.measure(line, sized(24.0f));
    TextStyle wrapped = sized(24.0f);
    wrapped.wrapWidth = 150.0f;
    const Vec2 many = f.text.measure(line, wrapped);
    CHECK(many.x <= 150.0f);
    CHECK(many.y > one.y * 2.0f);

    // Explicit line breaks work without wrapping too.
    CHECK(f.text.measure("one\ntwo", sized(24.0f)).y > one.y * 1.5f);
}

TEST_CASE("rasterized text is cached while used and dropped when not") {
    TextFixture f;
    const Texture* first = f.text.rasterize("Score: 10", sized(24.0f));
    REQUIRE(first != nullptr);
    TextStyle red = sized(24.0f);
    red.color = {1.0f, 0.0f, 0.0f, 1.0f};
    CHECK(f.text.rasterize("Score: 10", red) == first); // colour is applied when drawing
    CHECK(f.text.cachedCount() == 1);
    f.text.rasterize("Score: 20", sized(24.0f));
    CHECK(f.text.cachedCount() == 2);

    // Text survives one frame without being drawn, then goes.
    f.text.endFrame();
    f.text.rasterize("Score: 20", sized(24.0f));
    f.text.endFrame();
    CHECK(f.text.cachedCount() == 2);
    f.text.endFrame();
    CHECK(f.text.cachedCount() == 1);
    f.text.endFrame();
    CHECK(f.text.cachedCount() == 0);
}

TEST_CASE("fonts load from assets, and a missing font draws nothing") {
    test::TempDir dir("text-fonts");
    const auto bytes = fs::readFile(test::sourceDir() + "/engine/assets/fonts/Inter-Regular.otf");
    REQUIRE(bytes.has_value());
    dir.write("fonts/mine.otf", *bytes);
    TextFixture f(dir.path());

    TextStyle mine = sized(24.0f);
    mine.font = "fonts/mine.otf";
    CHECK(f.text.measure("Hello", mine) == f.text.measure("Hello", sized(24.0f)));

    TextStyle missing = sized(24.0f);
    missing.font = "fonts/missing.ttf";
    CHECK(f.text.measure("Hello", missing) == Vec2{});

    dir.write("fonts/broken.ttf", "not a font");
    TextStyle broken = sized(24.0f);
    broken.font = "fonts/broken.ttf";
    CHECK(f.text.measure("Hello", broken) == Vec2{});
}

TEST_CASE("renderText places world, screen, and 3D labels") {
    World world;
    registerRenderComponents(world.registry());
    registerRender3DComponents(world.registry());
    TextFixture f;
    f.renderer.beginFrame({{0.0f, 0.0f}, 6.0f, {}}); // 100 px per unit, centre at (400, 300)

    const Entity sign = world.create("sign");
    world.add<Transform2D>(sign, {});
    Text text;
    text.text = "Shop";
    text.size = 0.5f; // 50 px
    text.layer = 7;
    world.add<Text>(sign, text);

    const Entity score = world.create("score");
    ScreenText hud;
    hud.text = "Score: 0";
    hud.anchor = {1.0f, 0.0f};
    hud.offset = {-16.0f, 16.0f};
    hud.pivot = {1.0f, 0.0f};
    hud.layer = 1001;
    world.add<ScreenText>(score, hud);

    const Entity hero = world.create("hero");
    world.add<Transform3D>(hero, {});
    Label3D label;
    label.text = "Hero";
    label.offset = {0.0f, 0.0f, 0.0f};
    label.pivot = {0.5f, 0.5f};
    label.layer = 950;
    world.add<Label3D>(hero, label);

    const Entity far = world.create("far");
    Transform3D farAway;
    farAway.position = {0.0f, 0.0f, -100.0f};
    world.add<Transform3D>(far, farAway);
    label.text = "Too far";
    label.maxDistance = 50.0f;
    label.layer = 951;
    world.add<Label3D>(far, label);

    // A camera at z = 10 looking down -Z: the origin lands in the screen's centre.
    TextView3D view;
    Transform3D eye;
    eye.position = {0.0f, 0.0f, 10.0f};
    Camera3D camera;
    view.viewProjection = projectionMatrix(camera, 800.0f / 600.0f) * viewMatrix(eye);
    view.eye = eye.position;
    view.viewport = {800.0f, 600.0f};

    renderText(world, f.text, 1.0f, &view);
    f.renderer.endFrame();

    const DrawCommand* world2D = onLayer(f.renderer, 7);
    REQUIRE(world2D != nullptr);
    CHECK(world2D->dest.x + world2D->dest.w / 2.0f == doctest::Approx(400.0f).epsilon(0.01));
    CHECK(world2D->dest.h == doctest::Approx(f.text.measure("Shop", sized(50.0f)).y));

    const DrawCommand* screen = onLayer(f.renderer, 1001);
    REQUIRE(screen != nullptr);
    CHECK(screen->dest.x + screen->dest.w == doctest::Approx(784.0f));
    CHECK(screen->dest.y == doctest::Approx(16.0f));

    const DrawCommand* near = onLayer(f.renderer, 950);
    REQUIRE(near != nullptr);
    CHECK(near->dest.x + near->dest.w / 2.0f == doctest::Approx(400.0f).epsilon(0.01));
    CHECK(near->dest.y + near->dest.h / 2.0f == doctest::Approx(300.0f).epsilon(0.01));
    CHECK(onLayer(f.renderer, 951) == nullptr); // beyond maxDistance
}

TEST_CASE("Lua draws and measures text with ui.text and ui.measureText") {
    test::TempDir dir("text-game");
    dir.write("game.json", R"({"startScene": "scenes/main.json"})");
    dir.write("scenes/main.json", R"({"entities": [
      {"name": "camera", "Transform2D": {}, "Camera2D": {}},
      {"name": "hud", "Transform2D": {}, "Script": {"path": "scripts/hud.lua"}},
      {"name": "title", "ScreenText": {"text": "Title", "anchor": {"x": 0.5, "y": 0.5},
                                       "offset": {"x": 0, "y": 0}, "pivot": {"x": 0.5, "y": 0.5},
                                       "layer": 1002}}
    ]})");
    dir.write("scripts/hud.lua", R"(
local M = {}
function M:update(dt)
    local w, h = ui.measureText("Hello", {size = 32})
    world.set(self.entity, "Transform2D", {position = {x = w, y = h}})
    ui.text(10, 20, "Hello", {size = 32, color = {r = 1, g = 0, b = 0}, layer = 1003})
end
return M
)");
    const auto settings = GameSettings::load(dir.path());
    REQUIRE(settings.has_value());
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = 5;
    Game game(config, *settings);
    CHECK(game.run() == 0);

    const Vec2 measured = game.world().get<Transform2D>(game.world().findByName("hud"))->position;
    CHECK(measured.x > 40.0f);
    CHECK(measured.y > 20.0f);

    const DrawCommand* hello = onLayer(game.renderer(), 1003);
    REQUIRE(hello != nullptr);
    CHECK(hello->dest.x == doctest::Approx(10.0f));
    CHECK(hello->dest.y == doctest::Approx(20.0f));
    CHECK(hello->dest.w == doctest::Approx(measured.x));
    CHECK(hello->color.g == doctest::Approx(0.0f));

    const DrawCommand* title = onLayer(game.renderer(), 1002);
    REQUIRE(title != nullptr);
    const Vec2 out = game.renderer().outputSize();
    CHECK(title->dest.x + title->dest.w / 2.0f == doctest::Approx(out.x / 2.0f).epsilon(0.01));
}

TEST_CASE("numbers and Latin words are turned around inside right-to-left lines") {
    CHECK(prepareRightToLeft("Coins: 12") == "Coins: 12");
    CHECK(prepareRightToLeft("Caf\u00E9 \u65E5\u672C 12") == "Caf\u00E9 \u65E5\u672C 12");
    CHECK(prepareRightToLeft("שלום 123") == "שלום 321");
    CHECK(prepareRightToLeft("שלום 1,234.5 / 67") == "שלום 5.432,1 / 76");
    CHECK(prepareRightToLeft("12 שלום 50% $30") == "21 שלום %05 03$");
    CHECK(prepareRightToLeft("שלום Big (old) Ben, 7!") == "שלום 7 ,neB (dlo) giB!");
    CHECK(prepareRightToLeft("One 12\nשלום 12\n") == "One 12\nשלום 21\n");
    CHECK(prepareRightToLeft("שלום e\u0301a") == "שלום ae\u0301");
}
