// GameTool hooks, which tools such as the editor use to steer a running game.
#include "TestUtil.hpp"

#include <splitter/ecs/Transform.hpp>
#include <splitter/render/Renderer2D.hpp>
#include <splitter/runtime/Game.hpp>

#include <doctest/doctest.h>

using namespace splitter;

namespace {

constexpr const char* kScene = R"({"entities": [
  {"name": "camera", "Transform2D": {}, "Camera2D": {}},
  {"name": "mover", "Transform2D": {}, "Script": {"path": "scripts/move.lua"}}
]})";

constexpr const char* kMove = R"(
local M = {}
function M:update(dt)
    local t = world.get(self.entity, "Transform2D")
    world.set(self.entity, "Transform2D", {position = {x = t.position.x + 1}})
end
return M
)";

struct Counts {
    int started = 0;
    int frames = 0;
    int loads = 0;
    int shutdowns = 0;
};

/// Lets every other step run, draws into a corner, and counts what it saw.
/// (The game destroys its tools when it shuts down, so counts live outside.)
class Probe final : public GameTool {
public:
    explicit Probe(Counts& counts) : m_counts(counts) {}
    bool onStart(Game& game) override {
        ++m_counts.started;
        game.renderer().setViewport(Rect{100.0f, 50.0f, 400.0f, 300.0f});
        CameraView view;
        view.center = {42.0f, 0.0f};
        view.viewHeight = 3.0f;
        game.setViewOverride(view);
        return true;
    }
    bool shouldSimulate(Game& /*game*/) override { return (m_step++ % 2) == 0; }
    void onFrame(Game& /*game*/, double /*delta*/) override { ++m_counts.frames; }
    void onSceneLoaded(Game& /*game*/) override { ++m_counts.loads; }
    void onShutdown(Game& /*game*/) override { ++m_counts.shutdowns; }

private:
    Counts& m_counts;
    int m_step = 0;
};

} // namespace

TEST_CASE("tools can pause the simulation, move the view, and see scene loads") {
    test::TempDir dir("game-tools");
    dir.write("game.json", R"({"startScene": "scenes/main.json"})");
    dir.write("scenes/main.json", kScene);
    dir.write("scripts/move.lua", kMove);
    const auto settings = GameSettings::load(dir.path());
    REQUIRE(settings.has_value());
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = 20;
    Game game(config, *settings);
    Counts p;
    game.addTool(std::make_unique<Probe>(p));
    CHECK(game.run() == 0);

    CHECK(p.started == 1);
    CHECK(p.frames == 20);
    CHECK(p.loads == 1);
    CHECK(p.shutdowns == 1);
    // Half of the 20 steps ran (the first update only starts the script).
    const float x = game.world().get<Transform2D>(game.world().findByName("mover"))->position.x;
    CHECK(x >= 8.0f);
    CHECK(x <= 10.0f);
    // The override replaced the scene camera, and the viewport set the output size.
    CHECK(game.renderer().camera().center.x == doctest::Approx(42.0f));
    CHECK(game.renderer().outputSize().x == doctest::Approx(400.0f));
    CHECK(game.renderer().outputSize().y == doctest::Approx(300.0f));
}

TEST_CASE("loadSceneJson swaps the world without touching the scene file") {
    test::TempDir dir("game-tools-json");
    dir.write("game.json", R"({"startScene": "scenes/main.json"})");
    dir.write("scenes/main.json", kScene);
    dir.write("scripts/move.lua", kMove);
    const auto settings = GameSettings::load(dir.path());
    REQUIRE(settings.has_value());
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = 1;
    Game game(config, *settings);
    CHECK(game.run() == 0);
    std::string error;
    CHECK(game.loadSceneJson(R"({"entities": [{"name": "solo", "Transform2D": {}}]})", {}, &error));
    CHECK(game.world().size() == 1);
    CHECK(game.currentScene() == "scenes/main.json");
    CHECK_FALSE(game.loadSceneJson(R"({"entities": [{"Nope": {}}]})", {}, &error));
    CHECK(error.find("Nope") != std::string::npos);
    CHECK(game.world().findByName("solo") != kNullEntity); // kept on error
}
