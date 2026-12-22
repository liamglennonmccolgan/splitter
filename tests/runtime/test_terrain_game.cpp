// Terrain in a running game: scene files, drawing, Lua, and saved games.
#include "TestUtil.hpp"

#include <splitter/ecs/Transform.hpp>
#include <splitter/render/Components3D.hpp>
#include <splitter/render/RenderSystem3D.hpp>
#include <splitter/runtime/Game.hpp>
#include <splitter/scene/Scene.hpp>
#include <splitter/script/ScriptEngine.hpp>
#include <splitter/terrain/TerrainBrush.hpp>
#include <splitter/terrain/TerrainFile.hpp>
#include <splitter/terrain/TerrainSystem.hpp>

#include <doctest/doctest.h>

using namespace splitter;

namespace {

std::unique_ptr<Game> makeGame(const test::TempDir& dir, int frames) {
    auto settings = GameSettings::load(dir.path());
    REQUIRE(settings.has_value());
    settings->saveDirectory = dir.path() + "/saves";
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = static_cast<std::uint64_t>(frames);
    return std::make_unique<Game>(config, *settings);
}

constexpr const char* kLand = R"({"entities": [
  {"name": "camera", "Transform3D": {"position": {"x": 0.0, "y": 8.0, "z": 20.0}},
   "Camera3D": {}},
  {"name": "land", "Transform3D": {}, "Collider": {"shape": "mesh"}, "MeshRenderer": {},
   "Terrain": {"file": "land.terrain.json"},
   "children": [
     {"name": "rock", "MeshRenderer": {}, "TerrainLayer": {"mask": "rock"}},
     {"name": "grass", "MeshRenderer": {"mesh": "cube"},
      "Foliage": {"density": 2.0, "avoid": ["rock"], "drawDistance": 200.0, "maxSlope": 30.0}}
   ]}SCRIPT
]})";

void writeLand(const test::TempDir& dir, const std::string& script) {
    TerrainData data(64, 64, 1.0f);
    terrain::paint(data, "rock", {{-20, -10}, 5.0f, 1.0f}, 1.0f, 1.0f);
    for (const auto& file : saveTerrain(data, "land.terrain.json")) {
        dir.write(file.assetPath, file.bytes);
    }
    std::string scene = kLand;
    std::string extra;
    if (!script.empty()) {
        dir.write("scripts/digger.lua", script);
        extra = R"(, {"name": "digger", "Script": {"path": "scripts/digger.lua"}})";
    }
    scene.replace(scene.find("SCRIPT"), 6, extra);
    dir.write("scenes/main.json", scene);
    dir.write("game.json", R"({"graphics": "3d", "startScene": "scenes/main.json"})");
}

class Watcher final : public GameTool {
public:
    std::function<void(Game&, int)> look;
    void onFrame(Game& game, double) override { look(game, ++m_frame); }

private:
    int m_frame = 0;
};

} // namespace

TEST_CASE("terrain, layers, and foliage survive a scene file and are drawn") {
    test::TempDir dir("terrain-draw");
    writeLand(dir, "");
    auto game = makeGame(dir, 8);
    auto watcher = std::make_unique<Watcher>();
    int checked = 0;
    std::size_t drawn = 0;
    watcher->look = [&](Game& g, int frame) {
        World& world = g.world();
        const RenderStats3D& stats = g.renderer3D().stats();
        const Entity grass = world.findByName("grass");
        if (frame == 3) {
            CHECK(world.get<Foliage>(grass)->maxSlope == doctest::Approx(degreesToRadians(30.0f)));
            const std::string saved = scene::save(world);
            World again;
            g.registerAllComponents(again.registry());
            std::string error;
            REQUIRE_MESSAGE(scene::load(again, saved, &error), error);
            CHECK(scene::save(again) == saved);
            CHECK(stats.scattered > 2000); // the tiles in view
            CHECK(stats.triangles > 2000);
            drawn = stats.scattered;
            world.get<MeshRenderer>(grass)->visible = false;
            ++checked;
        } else if (frame == 5) {
            CHECK(stats.scattered == 0);
            CHECK(drawn > 0);
            // A change is seen in the ground that is drawn.
            g.terrains().edit(world, world.findByName("land"), [](TerrainData& data) {
                terrain::raise(data, {{0, 0}, 6.0f, 0.5f}, 3.0f);
            });
            ++checked;
        } else if (frame == 7) {
            const auto top = terrainAt(world, {0, 0, 0});
            REQUIRE(top.has_value());
            CHECK(top->position.y == doctest::Approx(3.0f));
            ++checked;
        }
    };
    game->addTool(std::move(watcher));
    CHECK(game->run() == 0);
    CHECK(checked == 3);
}

TEST_CASE("scripts dig, paint, and ask about terrain") {
    test::TempDir dir("terrain-lua");
    writeLand(dir, R"(
local M = {}
local at = {x = 10, y = 0, z = 10}
function M:start()
    assert(terrain.height(at) == 0, "ground is there when scripts start")
    assert(terrain.height({x = 500, y = 0, z = 0}) == nil)
    assert(terrain.mask({x = -20, y = 0, z = -10}, "rock") == 1)
    assert(terrain.mask(at, "rock") == 0)
    assert(terrain.raise(at, 6, -2))
    assert(terrain.paint(at, 3, "burnt"))
    assert(not terrain.raise({x = 500, y = 0, z = 0}, 6, -2))
    assert(not pcall(terrain.raise, at, 6))
    assert(not pcall(terrain.paint, at, 6, 5))
end
function M:update()
    self.steps = (self.steps or 0) + 1
    if self.steps == 3 then
        local p, n, e = terrain.at(at)
        assert(math.abs(p.y + 2) < 0.001 and n.y > 0.99 and e == world.find("land"))
        assert(terrain.mask(at, "burnt") == 1)
        assert(terrain.smooth(at, 6))
        assert(terrain.level({x = 10, y = 1, z = 10}, 4, 1, {hardness = 1}))
        assert(terrain.roughen({x = -20, y = 0, z = 20}, 5, 1, 2))
    elseif self.steps == 5 then
        assert(math.abs(terrain.height(at) - 1) < 0.001)
        world.set(world.spawn("done"), "Transform3D", {})
    end
end
return M
)");
    auto game = makeGame(dir, 20);
    CHECK(game->run() == 0);
    CHECK(game->scripts().errorCount() == 0);
    CHECK(game->world().findByName("done") != kNullEntity);
}

TEST_CASE("saved games remember dug ground") {
    test::TempDir dir("terrain-save");
    writeLand(dir, R"(
local M = {}
local at = {x = 10, y = 0, z = 10}
function M:update()
    self.steps = (self.steps or 0) + 1
    if self.steps == 2 then
        terrain.raise(at, 6, -2)
        terrain.paint(at, 3, "burnt")
    elseif self.steps == 4 then
        save.game("slot")
        scene.load("scenes/main.json")
    end
end
return M
)");
    auto game = makeGame(dir, 12);
    CHECK(game->run() == 0);
    CHECK(game->scripts().errorCount() == 0);

    // Another run, without the script: as in the file until the save is loaded.
    writeLand(dir, R"(
local M = {}
function M:update()
    if terrain.height({x = 10, y = 0, z = 10}) == 0 then
        self.asked = (self.asked or 0) + 1
        assert(self.asked == 1)
        save.loadGame("slot")
    end
end
return M
)");
    game = makeGame(dir, 12);
    CHECK(game->run() == 0);
    const auto hole = terrainAt(game->world(), {10, 0, 10});
    REQUIRE(hole.has_value());
    CHECK(hole->position.y == doctest::Approx(-2.0f));
    const TerrainData& data = game->world().get<TerrainGround>(hole->terrain)->data;
    CHECK(data.maskAt(data.maskIndex("burnt"), 10, 10) == doctest::Approx(1.0f));
    CHECK(data.maskAt(data.maskIndex("rock"), -20, -10) == doctest::Approx(1.0f));
}
