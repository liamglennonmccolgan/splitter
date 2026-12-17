#include "TestUtil.hpp"

#include <splitter/camera/CameraRigs.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/render/Components3D.hpp>
#include <splitter/runtime/Game.hpp>

#include <doctest/doctest.h>

using namespace splitter;

namespace {

constexpr const char* kScene = R"({"entities": [
  {"name": "camera", "Transform3D": {}, "Camera3D": {},
   "OrbitCamera": {"target": "hero", "distance": 10.0, "followSharpness": 0.0}},
  {"name": "sun", "Transform3D": {"rotation": {"x": -60.0, "y": 30.0, "z": 0.0}},
   "DirectionalLight": {}},
  {"Transform3D": {"scale": {"x": 20.0, "y": 1.0, "z": 20.0}}, "MeshRenderer": {"mesh": "plane"}},
  {"name": "hero", "Transform3D": {"position": {"x": 2.0, "y": 0.0, "z": 0.0}},
   "MeshRenderer": {"mesh": "capsule"}, "Script": {"path": "scripts/hero.lua"}},
  {"Transform3D": {}, "MeshRenderer": {"mesh": "no-such-shape"}},
  {"Transform3D": {}, "PointLight": {}}
]})";

// Moves the hero and checks the camera script API headless.
constexpr const char* kHeroScript = R"(
local Hero = {}
function Hero:update(dt)
    local t = world.get(self.entity, "Transform3D")
    world.set(self.entity, "Transform3D", {position = {x = t.position.x + 1}})
    local p = camera.pickGround(640, 360)
    _G.picked = p ~= nil and math.abs(p.y) < 1e-3
    local x, y = camera.toScreen({x = t.position.x, y = 0, z = 0})
    _G.onScreen = x ~= nil and x >= 0 and x <= 1280
end
return Hero
)";

class TestGame : public Game {
public:
    using Game::Game;
};

} // namespace

TEST_CASE("a 3D game runs headless: scene, rigs, extraction, and the camera API") {
    test::TempDir dir("game3d");
    dir.write("game.json", R"({"startScene": "scenes/main.json", "graphics": "3d"})");
    dir.write("scenes/main.json", kScene);
    dir.write("scripts/hero.lua", kHeroScript);

    std::string error;
    auto settings = GameSettings::load(dir.path(), &error);
    REQUIRE_MESSAGE(settings.has_value(), error);
    CHECK(settings->use3D);
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = 10;
    TestGame game(config, *settings);
    CHECK(game.run() == 0);

    // The orbit camera followed the hero, who moved 1 m per step (start() takes the first).
    const World& world = game.world();
    const auto* hero = world.get<Transform3D>(world.findByName("hero"));
    REQUIRE(hero != nullptr);
    CHECK(hero->position.x == doctest::Approx(11.0f));
    const auto* rig = world.get<OrbitCamera>(world.findByName("camera"));
    CHECK(rig->focus.x == doctest::Approx(11.0f));

    // The last frame drew the floor and the hero (the unknown mesh is skipped).
    const RenderStats3D& stats = game.renderer3D().stats();
    CHECK(stats.submitted == 2);
    CHECK(stats.visible == 2);
    CHECK(stats.pointLights == 1);
    CHECK(stats.shadowCasters >= 1);
    CHECK(game.scripts().errorCount() == 0);
    CHECK(game.scripts().run("assert(_G.picked and _G.onScreen)"));
}

TEST_CASE("game.json rejects unknown graphics modes") {
    test::TempDir dir("game3d-bad");
    dir.write("game.json", R"({"graphics": "4d"})");
    std::string error;
    CHECK_FALSE(GameSettings::load(dir.path(), &error).has_value());
    CHECK(error.find("graphics") != std::string::npos);
}
