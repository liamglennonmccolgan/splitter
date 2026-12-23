// Liquids in a running game: scene files, Lua, events, saved games, and drawing.
#include "TestUtil.hpp"

#include <splitter/ecs/Transform.hpp>
#include <splitter/fluid/FluidSystem.hpp>
#include <splitter/physics/Physics.hpp>
#include <splitter/runtime/Game.hpp>
#include <splitter/script/ScriptEngine.hpp>

#include <doctest/doctest.h>

#include <functional>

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

constexpr const char* kPool3D = R"({"entities": [
  {"name": "camera", "Transform3D": {"position": {"x": 0.0, "y": 3.0, "z": 8.0}},
   "Camera3D": {}},
  {"name": "floor", "Transform3D": {"position": {"x": 0.0, "y": -0.5, "z": 0.0},
   "scale": {"x": 6.0, "y": 1.0, "z": 6.0}}, "Collider": {}},
  {"name": "pool", "Transform3D": {"position": {"x": 0.0, "y": 1.0, "z": 0.0}},
   "Water": {"size": {"x": 4.0, "y": 4.0}, "depth": 1.0}, "LiquidSurface": {}},
  {"name": "goo", "Transform3D": {"position": {"x": 0.0, "y": 5.0, "z": 0.0}},
   "Fluid": {"size": {"x": 0.4, "y": 0.4, "z": 0.4}, "joinsWater": false}, "LiquidSurface": {}},
  {"name": "crate", "Transform3D": {"position": {"x": 1.0, "y": 1.6, "z": 0.0}},
   "Collider": {}, "RigidBody": {"mass": 300.0}, "Script": {"path": "scripts/crate.lua"}}
]})";

constexpr const char* kPool2D = R"({"entities": [
  {"name": "camera", "Transform2D": {}, "Camera2D": {}},
  {"name": "floor", "Transform2D": {"position": {"x": 0.0, "y": -0.5},
   "scale": {"x": 6.0, "y": 1.0}}, "Collider2D": {}},
  {"name": "pool", "Transform2D": {"position": {"x": 0.0, "y": 1.0}},
   "Water": {"size": {"x": 4.0, "y": 4.0}, "depth": 1.0}, "LiquidSurface": {"layer": 7}},
  {"name": "goo", "Transform2D": {"position": {"x": 0.0, "y": 5.0}},
   "Fluid": {"size": {"x": 0.4, "y": 0.4, "z": 0.0}, "joinsWater": false},
   "LiquidSurface": {"layer": 8}},
  {"name": "crate", "Transform2D": {"position": {"x": 1.0, "y": 1.6}},
   "Collider2D": {}, "RigidBody2D": {"mass": 0.3}, "Script": {"path": "scripts/crate.lua"}}
]})";

class Watcher final : public GameTool {
public:
    std::function<void(Game&, int)> look;
    void onFrame(Game& game, double) override { look(game, ++m_frame); }

private:
    int m_frame = 0;
};

void writeGame(const test::TempDir& dir, bool twoD, const char* script) {
    dir.write("game.json", twoD ? R"({"startScene": "scenes/main.json"})"
                                : R"({"graphics": "3d", "startScene": "scenes/main.json"})");
    dir.write("scenes/main.json", twoD ? kPool2D : kPool3D);
    dir.write("scripts/crate.lua", script);
}

} // namespace

TEST_CASE("scripts hear about liquids, ask about them, and change them") {
    for (const bool twoD : {false, true}) {
        CAPTURE(twoD);
        test::TempDir dir(twoD ? "fluid-lua-2d" : "fluid-lua-3d");
        writeGame(dir, twoD, R"(
local Crate = {}
function Crate:onFluidEnter(event)
  if event.name ~= "pool" then return end -- the goo may land on it too
  assert(event.fluid == world.find("pool"))
  assert(type(event.speed) == "number" and event.speed > 0)
  assert(math.abs(event.point.y - 1) < 0.5)
  self.wet = true
end
function Crate:onFluidExit(event)
  if self.wet then world.spawn("dried") end
end
function Crate:update(dt)
  self.step = (self.step or 0) + 1
  local pool, goo = world.find("pool"), world.find("goo")
  if self.step == 60 and self.wet then
    world.spawn("got wet")
    local f = fluid.at({x = -1, y = 0.5, z = 0})
    assert(f.fluid == pool and f.depth > 0.3 and f.depth < 0.7)
    assert(math.abs(f.surface - 1) < 0.2 and f.velocity.x)
    assert(fluid.at({x = -1, y = 3, z = 0}) == nil)
    local all = fluid.volume()
    assert(all > fluid.volume(pool) and fluid.volume(goo) > 0)
    local half = fluid.volume(pool, {x = -1, y = 0.5, z = 0}, {x = 2, y = 2, z = 4})
    assert(half > 0.4 * fluid.volume(pool) and half < 0.6 * fluid.volume(pool))
    local hit, point, distance = fluid.raycast({x = -1, y = 9, z = 0}, {x = 0, y = -2, z = 0}, 20)
    assert(hit == pool and math.abs(point.y - 1) < 0.2 and math.abs(distance - 8) < 0.2)
    assert(fluid.raycast({x = -1, y = 9, z = 0}, {x = 0, y = 1, z = 0}) == nil)
    local shape = fluid.shape(pool)
    assert(shape.highest >= shape.lowest and shape.max.x > shape.min.x and shape.particles == 0)
    assert(math.abs(shape.volume - fluid.volume(pool)) < 1e-6 and shape.topSpeed > 0)
    local before = fluid.volume(goo)
    local added = fluid.add(goo, {x = 0, y = 8, z = 0}, 0.02, {x = 0, y = 1, z = 0})
    assert(added > 0.01 and math.abs(fluid.volume(goo) - before - added) < 1e-6)
    assert(fluid.remove(goo, {x = 0, y = 8, z = 0}, 1) > 0)
    fluid.push({x = 0, y = 0.5, z = 0}, 1, {x = 2, y = 0, z = 0})
    fluid.burst({x = 0, y = 0.5, z = 0}, 1, 2)
    fluid.clear(goo)
    assert(fluid.volume(goo) == 0 and fluid.shape(goo).min == nil)
    assert(not pcall(fluid.add, self.entity, {x = 0, y = 0}, 1))
    world.spawn("asked")
  elseif self.step == 70 then
    fluid.clear(pool)
  end
end
return Crate
)");
        auto game = makeGame(dir, 90);
        CHECK(game->run() == 0);
        CHECK(game->scripts().errorCount() == 0);
        CHECK(game->world().findByName("got wet").valid());
        CHECK(game->world().findByName("asked").valid());
        CHECK(game->world().findByName("dried").valid());
    }
}

TEST_CASE("saved games keep liquids as they were") {
    for (const bool twoD : {false, true}) {
        CAPTURE(twoD);
        test::TempDir dir(twoD ? "fluid-save-2d" : "fluid-save-3d");
        writeGame(dir, twoD, "return {}");
        auto game = makeGame(dir, 60);
        auto watcher = std::make_unique<Watcher>();
        double saved = 0.0;
        std::size_t drops = 0;
        int checked = 0;
        watcher->look = [&](Game& g, int frame) {
            FluidSystem& fluids = g.fluids();
            const Entity pool = g.world().findByName("pool");
            const Entity goo = g.world().findByName("goo");
            if (frame == 20) {
                (void)fluids.remove(pool, {-1, 0.5f, 0}, 1.0f);
                (void)fluids.remove(goo, {0.15f, 5, 0}, 0.2f);
                saved = fluids.volume(pool);
                drops = fluids.particles(goo)->size();
                CHECK(g.saveGame("one"));
            } else if (frame == 25) {
                fluids.clear(pool);
                fluids.clear(goo);
            } else if (frame == 30) {
                CHECK(fluids.volume(pool) == 0.0);
                CHECK(g.loadGame("one"));
                CHECK(fluids.volume(g.world().findByName("pool")) ==
                      doctest::Approx(saved).epsilon(0.001));
                CHECK(fluids.particles(g.world().findByName("goo"))->size() == drops);
                ++checked;
            } else if (frame == 50) {
                // It did not start over.
                CHECK(fluids.volume(pool) < 1.05 * saved);
                ++checked;
            }
        };
        game->addTool(std::move(watcher));
        CHECK(game->run() == 0);
        CHECK(checked == 2);
    }
}

TEST_CASE("a running game draws its liquids") {
    for (const bool twoD : {false, true}) {
        CAPTURE(twoD);
        test::TempDir dir(twoD ? "fluid-draw-2d" : "fluid-draw-3d");
        writeGame(dir, twoD, "return {}");
        auto game = makeGame(dir, 10);
        auto watcher = std::make_unique<Watcher>();
        bool checked = false;
        watcher->look = [&](Game& g, int frame) {
            if (frame != 8) {
                return;
            }
            checked = true;
            std::size_t liquids = 0;
            if (twoD) {
                for (const auto& command : g.renderer().commands()) {
                    liquids += command.layer == 7 || command.layer == 8 ? 1u : 0u;
                }
            } else {
                for (const Batch3D& batch : g.renderer3D().frame().batches) {
                    liquids += batch.liquid() ? 1u : 0u;
                }
            }
            CHECK(liquids == 2);
        };
        game->addTool(std::move(watcher));
        CHECK(game->run() == 0);
        CHECK(checked);
    }
}
