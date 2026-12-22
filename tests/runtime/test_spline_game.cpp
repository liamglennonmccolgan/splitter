// Splines in a running game: scene files, Lua, events, and drawing.
#include "TestUtil.hpp"

#include <splitter/ecs/Transform.hpp>
#include <splitter/render/Components3D.hpp>
#include <splitter/render/RenderSystem3D.hpp>
#include <splitter/render/SplineMesh.hpp>
#include <splitter/runtime/Game.hpp>
#include <splitter/scene/Scene.hpp>
#include <splitter/script/ScriptEngine.hpp>
#include <splitter/spline/SplineSystem.hpp>

#include <doctest/doctest.h>

using namespace splitter;

namespace {

std::unique_ptr<Game> makeGame(const test::TempDir& dir, int frames) {
    auto settings = GameSettings::load(dir.path());
    REQUIRE(settings.has_value());
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = static_cast<std::uint64_t>(frames);
    return std::make_unique<Game>(config, *settings);
}

constexpr const char* kTrack = R"({"entities": [
  {
    "name": "track",
    "Transform3D": {"position": {"x": 0.0, "y": 1.0, "z": 0.0}},
    "Spline": {
      "points": [
        {"x": 0.0, "y": 0.0, "z": 0.0},
        {"x": 0.0, "y": 0.0, "z": -10.0},
        {"x": 10.0, "y": 0.0, "z": -10.0}
      ],
      "modes": ["", "bezier"],
      "handlesIn": [{"x": 0.0, "y": 0.0, "z": 0.0}, {"x": -3.0, "y": 0.0, "z": 3.0}],
      "handlesOut": [{"x": 0.0, "y": 0.0, "z": 0.0}, {"x": 3.0, "y": 0.0, "z": -3.0}],
      "rolls": [0.0, 30.0],
      "widths": [1.0, 2.0]
    }
  }
]})";

} // namespace

TEST_CASE("splines survive a scene file unchanged") {
    World world;
    registerSplineComponents(world.registry());
    registerSplineRenderComponents(world.registry());
    std::string error;
    REQUIRE_MESSAGE(scene::load(world, kTrack, &error), error);
    const Spline& s = *world.get<Spline>(world.findByName("track"));
    REQUIRE(s.points.size() == 3);
    CHECK(s.points[2] == Vec3{10.0f, 0.0f, -10.0f});
    CHECK(s.handlesOut[1] == Vec3{3.0f, 0.0f, -3.0f});
    CHECK(s.rolls[1] == doctest::Approx(degreesToRadians(30.0f)));
    const std::string saved = scene::save(world);
    World again;
    registerSplineComponents(again.registry());
    registerSplineRenderComponents(again.registry());
    REQUIRE(scene::load(again, saved, &error));
    CHECK(scene::save(again) == saved);
    CHECK(*again.get<Spline>(again.findByName("track")) == s);
    CHECK_FALSE(scene::load(again, R"({"entities": [{"Spline": {"points": [1, 2]}}]})", &error));
}

TEST_CASE("scripts read splines, change them, and hear about their ends") {
    test::TempDir dir("spline-lua");
    dir.write("game.json", R"({"graphics": "3d", "startScene": "scenes/main.json"})");
    dir.write("scenes/main.json", R"({"entities": [
      {"name": "track", "Transform3D": {"position": {"x": 0.0, "y": 1.0, "z": 0.0}},
       "Spline": {"points": [{"x": 0.0, "y": 0.0, "z": 0.0}, {"x": 0.0, "y": 0.0, "z": -10.0}]}},
      {"name": "cart", "Transform3D": {}, "Script": {"path": "scripts/cart.lua"},
       "SplineFollower": {"spline": "track", "speed": 30.0, "mode": "once"}}
    ]})");
    dir.write("scripts/cart.lua", R"(
local M = {}
function M:start()
    local track = world.find("track")
    assert(math.abs(spline.length(track) - 10) < 0.001)
    local p = spline.at(track, 4)
    assert(math.abs(p.position.z + 4) < 0.001 and p.position.y == 1)
    assert(p.direction.z < -0.99 and p.up.y > 0.99 and p.width == 1)
    assert(math.abs(p.rotation.w) > 0.99)
    local distance, at = spline.nearest(track, {x = 5, y = 1, z = -7})
    assert(math.abs(distance - 7) < 0.01 and math.abs(at.x) < 0.001)
    assert(math.abs(spline.pointDistance(track, 2) - 10) < 0.001)
    assert(not pcall(spline.length, self.entity))
    assert(not pcall(spline.pointDistance, track, 0))
    -- Lists of points are ordinary tables.
    local s = world.get(track, "Spline")
    s.points[3] = {x = 0, y = 0, z = -20}
    world.set(track, "Spline", {points = s.points})
    assert(math.abs(spline.length(track) - 20) < 0.001)
end
function M:onSplineEnd(event)
    self.ends = (self.ends or 0) + 1
    assert(event.spline == "track")
    world.set(world.spawn("done" .. self.ends), "Transform3D", {})
end
return M
)");
    auto game = makeGame(dir, 90);
    CHECK(game->run() == 0);
    CHECK(game->scripts().errorCount() == 0);
    World& world = game->world();
    CHECK(world.findByName("done1") != kNullEntity);
    CHECK(world.findByName("done2") == kNullEntity);
    CHECK(world.get<Transform3D>(world.findByName("cart"))->position.z == doctest::Approx(-20.0f));
}

namespace {

/// Looks at the frame just drawn, then changes the scene.
class Watcher final : public GameTool {
public:
    std::function<void(Game&, int)> look;
    void onFrame(Game& game, double) override { look(game, ++m_frame); }

private:
    int m_frame = 0;
};

} // namespace

TEST_CASE("spline meshes are drawn with their MeshRenderer's material") {
    test::TempDir dir("spline-draw");
    dir.write("game.json", R"({"graphics": "3d", "startScene": "scenes/main.json"})");
    dir.write("scenes/main.json", R"({"entities": [
      {"name": "camera", "Transform3D": {"position": {"x": 0.0, "y": 5.0, "z": 10.0}},
       "Camera3D": {}},
      {"name": "road", "Transform3D": {}, "MeshRenderer": {},
       "Spline": {"points": [{"x": 0.0, "y": 0.0, "z": 0.0}, {"x": 0.0, "y": 0.0, "z": -10.0}]},
       "SplineMesh": {}},
      {"name": "posts", "Transform3D": {}, "MeshRenderer": {"mesh": "cylinder"},
       "SplineMesh": {"spline": "road", "shape": "repeat", "spacing": 5.0}}
    ]})");
    auto game = makeGame(dir, 8);
    auto watcher = std::make_unique<Watcher>();
    int checked = 0;
    watcher->look = [&](Game& g, int frame) {
        World& world = g.world();
        const Entity road = world.findByName("road");
        const Entity posts = world.findByName("posts");
        RenderAssets3D& assets = *g.renderAssets3D();
        if (frame == 3) {
            const Model* model = assets.model(world, road);
            REQUIRE(model != nullptr);
            CHECK(model->bounds.min.z == doctest::Approx(-10.0f));
            CHECK(assets.model(world, road) == model);
            const auto id = model->parts[0].mesh.id();
            CHECK(assets.model(world, road) == model);
            CHECK(model->parts[0].mesh.id() == id); // not rebuilt
            const Model* row = assets.model(world, posts);
            REQUIRE(row != nullptr);
            CHECK(row->parts[0].mesh.data().triangleCount() ==
                  3 * assets.model("cylinder")->parts[0].mesh.data().triangleCount());
            CHECK(g.renderer3D().stats().triangles ==
                  12 + row->parts[0].mesh.data().triangleCount());
            world.get<Spline>(road)->points[1].z = -20.0f;
            CHECK(assets.model(world, road)->bounds.min.z == doctest::Approx(-20.0f));
            CHECK(assets.model(world, posts)->bounds.min.z == doctest::Approx(-20.5f));
            ++checked;
        }
        if (frame == 5) {
            world.remove<Spline>(road);
            CHECK(assets.model(world, road) == nullptr); // nothing, rather than a cube
            ++checked;
        }
    };
    game->addTool(std::move(watcher));
    CHECK(game->run() == 0);
    CHECK(checked == 2);
}

TEST_CASE("2D games have splines too: followers, drawing, and Lua") {
    test::TempDir dir("spline-2d");
    dir.write("game.json", R"({"startScene": "scenes/main.json"})");
    dir.write("scenes/main.json", R"({"entities": [
      {"name": "camera", "Transform2D": {}, "Camera2D": {}},
      {"name": "hill", "Transform2D": {}, "SplineShape2D": {"filled": true, "layer": 3},
       "Spline": {"mode": "corner", "points": [{"x": 0.0, "y": 0.0}, {"x": 0.0, "y": 4.0},
                                               {"x": 4.0, "y": 0.0}]}},
      {"name": "bird", "Transform2D": {}, "Script": {"path": "scripts/bird.lua"},
       "SplineFollower": {"spline": "hill", "speed": 1.0, "offset": {"x": 0.0, "y": 0.5}}}
    ]})");
    dir.write("scripts/bird.lua", R"(
local M = {}
function M:start()
    local hill = world.find("hill")
    local p = spline.at(hill, 1)
    assert(p.position.z == nil and p.position.y == 1)
    assert(math.abs(p.rotation - math.pi / 2) < 0.001)
    local _, at = spline.nearest(hill, {x = -3, y = 2})
    assert(math.abs(at.y - 2) < 0.01)
end
return M
)");
    auto game = makeGame(dir, 60);
    auto watcher = std::make_unique<Watcher>();
    int shapes = 0;
    watcher->look = [&](Game& g, int frame) {
        if (frame == 30) {
            for (const DrawCommand& c : g.renderer().commands()) {
                shapes += c.geometry >= 0 && c.layer == 3;
            }
        }
    };
    game->addTool(std::move(watcher));
    CHECK(game->run() == 0);
    CHECK(game->scripts().errorCount() == 0);
    CHECK(shapes == 2); // the fill and the ribbon around it
    const auto* t = game->world().get<Transform2D>(game->world().findByName("bird"));
    // Flying straight up beside the left edge.
    CHECK(t->position.x == doctest::Approx(-0.5f));
    CHECK(t->position.y > 0.5f);
    CHECK(t->rotation == doctest::Approx(kPi / 2.0f));
}
