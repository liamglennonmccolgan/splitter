// The runtime wires physics into games: bodies move, scripts get onContact,
// and the Lua physics API works, in 2D games and 3D ones.
#include "TestUtil.hpp"

#include <splitter/ecs/Transform.hpp>
#include <splitter/runtime/Game.hpp>

#include <doctest/doctest.h>

using namespace splitter;

namespace {

constexpr const char* kScene2D = R"({"entities": [
  {"name": "ground", "Transform2D": {"position": {"x": 0.0, "y": -0.5}},
   "Collider2D": {"size": {"x": 20.0, "y": 1.0}}},
  {"name": "crate", "Transform2D": {"position": {"x": 0.0, "y": 3.0}},
   "Collider2D": {}, "RigidBody2D": {}, "Script": {"path": "scripts/crate.lua"}}
]})";

constexpr const char* kCrate2D = R"(
local Crate = {}
function Crate:onContact(other)
    _G.landedOn = world.name(other)
end
function Crate:update(dt)
    local hit, point, normal = physics.raycast({x = 5, y = 0.5}, {x = -1, y = 0}, 20)
    _G.rayHit = hit and world.name(hit)
    _G.overlap = #physics.overlap({x = 0, y = -0.5}, 0.1)
    _G.gravityY = physics.gravity().y
end
return Crate
)";

constexpr const char* kScene3D = R"({"entities": [
  {"name": "ground", "Transform3D": {"position": {"x": 0.0, "y": -0.5, "z": 0.0}},
   "Collider": {"size": {"x": 20.0, "y": 1.0, "z": 20.0}}},
  {"name": "crate", "Transform3D": {"position": {"x": 0.0, "y": 3.0, "z": 0.0}},
   "Collider": {}, "RigidBody": {}, "Script": {"path": "scripts/crate.lua"}}
]})";

constexpr const char* kCrate3D = R"(
local Crate = {}
function Crate:onContact(other)
    _G.landedOn = world.name(other)
end
function Crate:update(dt)
    local hit = physics.raycast({x = 5, y = 0.5, z = 0}, {x = -1, y = 0, z = 0}, 20)
    _G.rayHit = hit and world.name(hit)
    _G.overlap = #physics.overlap({x = 0, y = -0.5, z = 0}, 0.1)
    _G.gravityY = physics.gravity().y
end
return Crate
)";

class TestGame : public Game {
public:
    using Game::Game;
};

void play(const char* graphics, const char* scene, const char* script) {
    test::TempDir dir(std::string("game-physics-") + graphics);
    dir.write("game.json", std::string(R"({"startScene": "scenes/main.json", "graphics": ")") +
                               graphics + "\"}");
    dir.write("scenes/main.json", scene);
    dir.write("scripts/crate.lua", script);
    std::string error;
    auto settings = GameSettings::load(dir.path(), &error);
    REQUIRE_MESSAGE(settings.has_value(), error);
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = 120;
    TestGame game(config, *settings);
    CHECK(game.run() == 0);
    CHECK(game.scripts().errorCount() == 0);
    CHECK(game.scripts().run(R"(
        assert(_G.landedOn == "ground", tostring(_G.landedOn))
        assert(_G.rayHit == "crate", tostring(_G.rayHit))
        assert(_G.overlap == 1, tostring(_G.overlap))
        assert(math.abs(_G.gravityY + 9.81) < 1e-4)
    )"));
}

} // namespace

TEST_CASE("2D games simulate Collider2D bodies and expose physics to scripts") {
    play("2d", kScene2D, kCrate2D);
}

TEST_CASE("3D games simulate Collider bodies and expose physics to scripts") {
    play("3d", kScene3D, kCrate3D);
}
