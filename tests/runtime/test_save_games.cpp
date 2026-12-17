// Save slots, Lua save.*, prefabs from scripts, and whole-game save/load.
#include "TestUtil.hpp"

#include <splitter/ecs/Transform.hpp>
#include <splitter/runtime/Game.hpp>
#include <splitter/runtime/SaveStore.hpp>

#include <doctest/doctest.h>

using namespace splitter;

TEST_CASE("save slots are JSON files with safe names") {
    test::TempDir dir("save-store");
    SaveStore store(dir.path() + "/saves");
    CHECK(store.list().empty());
    CHECK(store.write("slot-1", R"({"a": 1})"));
    CHECK(store.write("options", "{}"));
    CHECK(store.exists("slot-1"));
    CHECK(store.read("slot-1") == R"({"a": 1})");
    CHECK(store.list() == std::vector<std::string>{"options", "slot-1"});
    CHECK_FALSE(store.write("../escape", "{}"));
    CHECK_FALSE(store.write("", "{}"));
    CHECK_FALSE(store.read("a/b").has_value());
    CHECK(store.remove("options"));
    CHECK_FALSE(store.exists("options"));
    CHECK_FALSE(SaveStore::defaultDirectory("My Game: Deluxe").empty());
}

namespace {

constexpr const char* kCounter = R"(
local M = {}
function M:start()
    self.count = self.count or 0
    self.started = (self.started or 0) + 1
end
function M:update(dt)
    self.count = self.count + 1
    local t = world.get(self.entity, "Transform2D")
    world.set(self.entity, "Transform2D", {position = {x = self.count, y = self.loaded or 0}})
end
function M:onSave()
    return {count = self.count, tags = {"a", "b"}, nested = {deep = true}}
end
function M:onLoad(state)
    self.count = state.count
    self.loaded = #state.tags + (state.nested.deep and 10 or 0)
end
return M
)";

/// Runs a game on `dir` for `frames` frames with `script` as scripts/director.lua.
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

TEST_CASE("Lua writes and reads save data, and spawns prefabs") {
    test::TempDir dir("save-lua");
    dir.write("game.json", R"({"startScene": "scenes/main.json"})");
    dir.write("prefabs/marker.json", R"({"name": "marker", "Transform2D": {}})");
    dir.write("scenes/main.json", R"({"entities": [
      {"name": "director", "Script": {"path": "scripts/director.lua"}}
    ]})");
    dir.write("scripts/director.lua", R"(
local M = {}
function M:start()
    assert(save.write("progress", {level = 3, name = "Ada", items = {"key", "map"}}))
    local p = save.read("progress")
    assert(p.level == 3 and p.name == "Ada" and p.items[2] == "map")
    assert(save.exists("progress") and not save.exists("other"))
    assert(save.read("other") == nil)
    assert(#save.list() == 1)
    assert(save.delete("progress") and not save.exists("progress"))
    local m = world.spawnPrefab("prefabs/marker.json", {x = 5, y = 6})
    assert(world.name(m) == "marker")
    assert(world.get(m, "Transform2D").position.x == 5)
    local ok = pcall(world.spawnPrefab, "prefabs/none.json")
    assert(not ok)
    self.ok = true
    world.spawn("passed")
end
return M
)");
    auto game = runGame(dir, 3);
    CHECK(game->world().findByName("passed").valid());
    CHECK(game->world().findByName("marker").valid());
}

TEST_CASE("a saved game restores the world and each script's onSave state") {
    test::TempDir dir("save-game");
    dir.write("game.json", R"({"startScene": "scenes/main.json"})");
    dir.write("scenes/main.json", R"({"entities": [
      {"name": "counter", "Transform2D": {}, "Script": {"path": "scripts/counter.lua"}},
      {"name": "director", "Script": {"path": "scripts/director.lua"}}
    ]})");
    dir.write("scripts/counter.lua", kCounter);
    // Saves on step 5, spawns an extra entity, then loads on step 8.
    dir.write("scripts/director.lua", R"(
local M = {}
function M:start() self.steps = 0 end
function M:update(dt)
    self.steps = self.steps + 1
    if self.steps == 5 then
        assert(save.game("quick"))
        world.spawn("after-save")
    elseif self.steps == 8 then
        assert(save.loadGame("quick"))
        assert(not save.loadGame("missing"))
    end
end
return M
)");
    auto game = runGame(dir, 12);
    World& world = game->world();
    // The entity spawned after saving is gone; the counter resumed from its
    // saved count (5 at save time) and ran onLoad.
    CHECK_FALSE(world.findByName("after-save").valid());
    const Transform2D* t = world.get<Transform2D>(world.findByName("counter"));
    REQUIRE(t != nullptr);
    CHECK(t->position.y == doctest::Approx(12.0f)); // 2 tags + 10 for nested.deep
    CHECK(t->position.x > 5.0f);
    CHECK(t->position.x < 11.0f);
    CHECK(game->saves().exists("quick"));
}
