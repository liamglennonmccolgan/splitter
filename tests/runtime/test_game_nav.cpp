// The runtime wires navigation into games: agents walk, and the Lua nav API
// works, in 2D games (tilemap grids) and 3D ones (navmeshes).
#include "TestUtil.hpp"

#include <splitter/ecs/Reflection.hpp>
#include <splitter/render/Components3D.hpp>
#include <splitter/runtime/Game.hpp>

#include <doctest/doctest.h>

using namespace splitter;

namespace {

constexpr const char* kScene2D = R"({"entities": [
  {"name": "level", "Transform2D": {},
   "Tilemap": {"solid": "#", "rows": ["#######", "#..#..#", "#..#..#", "#.....#", "#######"]}},
  {"name": "walker", "Transform2D": {"position": {"x": 1.5, "y": -1.5}},
   "NavAgent2D": {"speed": 6.0}, "Script": {"path": "scripts/walker.lua"}}
]})";

constexpr const char* kWalker2D = R"(
local Walker = {}
function Walker:start()
    local path = nav.findPath({x = 1.5, y = -1.5}, {x = 5.5, y = -1.5})
    _G.pathPoints = path and #path or 0
    _G.ordered = nav.setDestination(self.entity, {x = 5.5, y = -1.5})
end
function Walker:update(dt)
    _G.state = world.get(self.entity, "NavAgent2D").state
    _G.x = world.get(self.entity, "Transform2D").position.x
end
return Walker
)";

constexpr const char* kScene3D = R"({"entities": [
  {"name": "ground", "Transform3D": {"position": {"x": 0.0, "y": -0.5, "z": 0.0}},
   "Collider": {"size": {"x": 20.0, "y": 1.0, "z": 20.0}}},
  {"name": "wall", "Transform3D": {"position": {"x": 0.0, "y": 1.0, "z": -2.0}},
   "Collider": {"size": {"x": 0.5, "y": 2.0, "z": 14.0}}},
  {"name": "walker", "Transform3D": {"position": {"x": -5.0, "y": 0.0, "z": 0.0}},
   "NavAgent": {"speed": 6.0}, "Script": {"path": "scripts/walker.lua"}}
]})";

constexpr const char* kWalker3D = R"(
local Walker = {}
function Walker:start()
    local path = nav.findPath({x = -5, y = 0, z = 0}, {x = 5, y = 0, z = 0})
    _G.pathPoints = path and #path or 0
    local snapped = nav.nearest({x = 2, y = 1, z = 2})
    _G.snappedY = snapped and snapped.y or 99
    _G.random = nav.randomPoint({x = 0, y = 0, z = 0}, 3) ~= nil
    _G.ordered = nav.setDestination(self.entity, {x = 5, y = 0, z = 0})
end
function Walker:update(dt)
    _G.state = world.get(self.entity, "NavAgent").state
    _G.x = world.get(self.entity, "Transform3D").position.x
end
return Walker
)";

void play(const char* graphics, const char* scene, const char* script, int frames) {
    test::TempDir dir(std::string("game-nav-") + graphics);
    dir.write("game.json", std::string(R"({"startScene": "scenes/main.json", "graphics": ")") +
                               graphics + "\"}");
    dir.write("scenes/main.json", scene);
    dir.write("scripts/walker.lua", script);
    std::string error;
    auto settings = GameSettings::load(dir.path(), &error);
    REQUIRE_MESSAGE(settings.has_value(), error);
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = frames;
    Game game(config, *settings);
    CHECK(game.run() == 0);
    CHECK(game.scripts().errorCount() == 0);
    CHECK(game.scripts().run(R"(
        assert(_G.ordered == true)
        assert(_G.pathPoints >= 3, tostring(_G.pathPoints))
        assert(_G.state == "arrived", tostring(_G.state))
        assert(math.abs(_G.x - 5) < 0.6, tostring(_G.x))
    )"));
    if (std::string_view(graphics) == "3d") {
        CHECK(game.scripts().run(R"(
            assert(math.abs(_G.snappedY) < 0.3, tostring(_G.snappedY))
            assert(_G.random == true)
        )"));
    }
}

} // namespace

TEST_CASE("a 2D game walks NavAgent2Ds around tilemap walls from Lua") {
    play("2d", kScene2D, kWalker2D, 180);
}

TEST_CASE("a 3D game walks NavAgents around walls from Lua") {
    play("3d", kScene3D, kWalker3D, 360);
}

TEST_CASE("mesh renderers have an offset for meshes that stand on their position") {
    World world;
    registerRender3DComponents(world.registry());
    const auto* info = world.registry().find("MeshRenderer");
    REQUIRE(info != nullptr);
    REQUIRE(info->field("offset") != nullptr);
    CHECK(info->field("offset")->type == FieldType::Vec3);
}
