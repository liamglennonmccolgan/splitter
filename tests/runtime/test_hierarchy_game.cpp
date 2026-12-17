// Parents and children in a running game: Lua, propagation each step, and save games.
#include "TestUtil.hpp"

#include <splitter/ecs/Transform.hpp>
#include <splitter/runtime/Game.hpp>

#include <doctest/doctest.h>

using namespace splitter;

namespace {

std::unique_ptr<Game> runGame(const test::TempDir& dir, int frames) {
    auto settings = GameSettings::load(dir.path());
    REQUIRE(settings.has_value());
    settings->saveDirectory = dir.path() + "/saves";
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = static_cast<std::uint64_t>(frames);
    auto game = std::make_unique<Game>(config, *settings);
    CHECK(game->run() == 0);
    return game;
}

} // namespace

TEST_CASE("scripts attach and detach children, which follow their parent each step") {
    test::TempDir dir("hierarchy-lua");
    dir.write("game.json", R"({"startScene": "scenes/main.json"})");
    dir.write("scenes/main.json", R"({"entities": [
      {
        "name": "cart",
        "Transform2D": {},
        "Script": {"path": "scripts/cart.lua"},
        "children": [{"name": "wheel", "Transform2D": {"position": {"x": 1.0, "y": 0.0}}}]
      }
    ]})");
    dir.write("scripts/cart.lua", R"(
local M = {}
function M:start()
    local wheel = world.find("wheel")
    assert(world.parent(wheel) == self.entity)
    assert(#world.children(self.entity) == 1)
    self.flag = world.spawn("flag")
    world.set(self.flag, "Transform2D", {position = {x = 0, y = 2}})
    -- false: the flag's transform is relative to the cart.
    assert(world.setParent(self.flag, self.entity, false))
    assert(not world.setParent(self.entity, self.flag)) -- no loops
    local loose = world.spawn("loose")
    world.set(loose, "Transform2D", {position = {x = 50, y = 0}})
    assert(world.setParent(loose, self.entity))
    assert(world.setParent(loose, nil))
    assert(world.parent(loose) == nil)
    self.steps = 0
end
function M:update(dt)
    self.steps = self.steps + 1
    local t = world.get(self.entity, "Transform2D")
    world.set(self.entity, "Transform2D", {position = {x = t.position.x + 1}})
    world.updateTransforms() -- read the flag's new place within this step
    local f = world.get(self.flag, "Transform2D")
    assert(f.position.x == t.position.x + 1 and f.position.y == 2)
end
return M
)");
    auto game = runGame(dir, 10);
    World& world = game->world();
    const Entity cart = world.findByName("cart");
    const float x = world.get<Transform2D>(cart)->position.x;
    CHECK(x > 5.0f);
    CHECK(world.get<Transform2D>(world.findByName("wheel"))->position.x ==
          doctest::Approx(x + 1.0f));
    CHECK(world.get<Transform2D>(world.findByName("flag"))->position == Vec2{x, 2.0f});
    CHECK(world.get<Transform2D>(world.findByName("loose"))->position.x == doctest::Approx(50.0f));
    CHECK(game->scripts().errorCount() == 0);
}

TEST_CASE("a saved game restores the scripts of a prefab's children") {
    test::TempDir dir("hierarchy-save");
    dir.write("game.json", R"({"startScene": "scenes/main.json"})");
    dir.write("prefabs/rig.json", R"({
      "name": "rig",
      "Transform2D": {},
      "children": [
        {"name": "a", "Transform2D": {}},
        {"name": "b", "Transform2D": {}, "Script": {"path": "scripts/counter.lua"}}
      ]
    })");
    dir.write("scenes/main.json", R"({"entities": [
      {"Prefab": {"path": "prefabs/rig.json"}, "children": [{"name": "extra", "Transform2D": {}}]},
      {"name": "director", "Script": {"path": "scripts/director.lua"}}
    ]})");
    dir.write("scripts/counter.lua", R"(
local M = {}
function M:start() self.count = self.count or 0 end
function M:update(dt) self.count = self.count + 1 end
function M:onSave() return {count = self.count} end
function M:onLoad(state)
    self.count = state.count
    world.set(self.entity, "Name", {value = "b-loaded-" .. state.count})
end
return M
)");
    dir.write("scripts/director.lua", R"(
local M = {}
function M:start() self.steps = 0 end
function M:update(dt)
    self.steps = self.steps + 1
    if self.steps == 5 then
        assert(save.game("quick"))
    elseif self.steps == 8 then
        assert(save.loadGame("quick"))
    end
end
return M
)");
    auto game = runGame(dir, 12);
    World& world = game->world();
    const Entity rig = world.findByName("rig");
    REQUIRE(rig.valid());
    REQUIRE(world.childrenOf(rig).size() == 3);
    // The counter's state went back to its own entity, not a sibling.
    const Entity b = world.childrenOf(rig)[1];
    CHECK(world.nameOf(b).starts_with("b-loaded-"));
    CHECK(world.nameOf(world.childrenOf(rig)[2]) == "extra");
    CHECK(game->scripts().errorCount() == 0);
}
