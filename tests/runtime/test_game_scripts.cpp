// What the runtime lets scripts do besides physics: read a game's own data files, and turn
// screen positions into places in a 2D world.
#include "TestUtil.hpp"

#include <splitter/runtime/Game.hpp>

#include <doctest/doctest.h>

#include <memory>

using namespace splitter;

namespace {

std::unique_ptr<Game> playOnce(const test::TempDir& dir) {
    dir.write("game.json", R"({"startScene": "scenes/main.json", "uiScale": 2})");
    dir.write("scenes/main.json", R"({"entities": [
      {"name": "camera", "Transform2D": {"position": {"x": 10.0, "y": 5.0}},
       "Camera2D": {"viewHeight": 10.0}}]})");
    std::string error;
    auto settings = GameSettings::load(dir.path(), &error);
    REQUIRE_MESSAGE(settings.has_value(), error);
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = 2;
    auto game = std::make_unique<Game>(config, *settings);
    CHECK(game->run() == 0);
    return game;
}

} // namespace

TEST_CASE("scripts read the data files of their game") {
    const test::TempDir dir("game-data");
    dir.write("data/items.json", R"([{"id": "bat", "damage": 22, "flags": []}])");
    dir.write("data/notes.txt", "hello");
    dir.write("data/broken.json", "[1, 2");
    const auto game = playOnce(dir);
    CHECK(game->scripts().run(R"(
        local items = assets.json("data/items.json")
        assert(items[1].id == "bat" and items[1].damage == 22 and #items[1].flags == 0)
        assert(assets.text("data/notes.txt") == "hello")
        assert(assets.json("data/none.json") == nil and assets.text("none.txt") == nil)

        local files = {}
        for _, path in ipairs(assets.list("data")) do files[path] = true end
        assert(files["items.json"] and files["notes.txt"], "not listed")

        -- A broken file says which one and where, rather than looking like a missing one.
        local ok, message = pcall(assets.json, "data/broken.json")
        assert(not ok and message:find("data/broken.json", 1, true), tostring(message))

        -- Nothing outside the game's own folder.
        for _, path in ipairs({"../secret.txt", "data/../../secret.txt", "/etc/passwd"}) do
            assert(not pcall(assets.text, path), path)
            assert(not pcall(assets.json, path), path)
            assert(not pcall(assets.list, path), path)
        end
    )"));
}

TEST_CASE("2D scripts turn screen positions into world ones and back") {
    const test::TempDir dir("game-camera-2d");
    const auto game = playOnce(dir);
    CHECK(game->scripts().run(R"(
        local width, height = ui.size()
        local middle = camera.toWorld(width / 2, height / 2)
        assert(math.abs(middle.x - 10) < 1e-3 and math.abs(middle.y - 5) < 1e-3)
        local top = camera.toWorld(width / 2, 0)
        assert(math.abs(top.y - 10) < 1e-3, tostring(top.y))
        local x, y = camera.toScreen(top)
        assert(math.abs(x - width / 2) < 1e-3 and math.abs(y) < 1e-3)
    )"));
}
