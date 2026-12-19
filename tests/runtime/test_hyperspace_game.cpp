// Hyperspaces in a running game: bodies cross cells, the world re-centers on
// the observer, cameras turn with it, and scripts use the ndim module.
#include "TestUtil.hpp"

#include <splitter/camera/CameraRigs.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ndim/Components.hpp>
#include <splitter/ndim/HyperSystem.hpp>
#include <splitter/render/Renderer3D.hpp>
#include <splitter/runtime/Game.hpp>

#include <doctest/doctest.h>

#include <cmath>

using namespace splitter;

namespace {

constexpr const char* kScene = R"({"entities": [
  {"name": "space", "HyperStructure": {"shape": "tesseract", "edgeLength": 10.0,
                                       "observer": "walker", "viewDepth": 2}},
  {"name": "camera", "Transform3D": {}, "Camera3D": {},
   "FirstPersonCamera": {"follow": "walker"}},
  {"name": "walker", "Transform3D": {}, "HyperBody": {"cell": 0},
   "Script": {"path": "scripts/walker.lua"}},
  {"name": "gem", "Transform3D": {}, "HyperBody": {"cell": 0, "position": {"x": 0.0, "y": 0.0, "z": 3.0},
                                                    "crossesCells": false},
   "MeshRenderer": {"mesh": "sphere"}},
  {"name": "emblem", "Transform3D": {"position": {"x": 0.0, "y": 2.0, "z": 0.0}},
   "HyperShape": {"shape": "tesseract", "spin": [0.0, 0.0, 90.0, 0.0, 0.0, 0.0],
                  "showFaces": true, "showVertices": true}}
]})";

// Walks straight ahead (along its own forward) half a meter per step.
constexpr const char* kWalker = R"(
local W = {}
function W:start()
    assert(ndim.cellCount() == 8)
    assert(#ndim.neighbors(0) == 6)
    local shape = ndim.shape("24-cell")
    assert(shape.dimension == 4 and shape.counts[1] == 24 and shape.counts[4] == 24)
    assert(#shape.edges == 96 and #shape.vertices[1] == 4)
    assert(ndim.planes(4)[3] == "xw")
    assert(ndim.shape("blob") == nil)
    _G.views = {}
    _G.lastView = ndim.viewCell()
end
function W:update(dt)
    local t = world.get(self.entity, "Transform3D")
    local f = math3d.forward(t.rotation)
    world.set(self.entity, "Transform3D", {position = {
        x = t.position.x + f.x * 0.5, y = t.position.y + f.y * 0.5, z = t.position.z + f.z * 0.5}})
    if ndim.viewCell() ~= _G.lastView then
        _G.lastView = ndim.viewCell()
        table.insert(_G.views, _G.lastView)
        assert(ndim.cell(self.entity) == _G.lastView)
    end
end
return W
)";

std::unique_ptr<Game> runGame(const test::TempDir& dir, int frames) {
    auto settings = GameSettings::load(dir.path());
    REQUIRE(settings.has_value());
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = static_cast<std::uint64_t>(frames);
    auto game = std::make_unique<Game>(config, *settings);
    CHECK(game->run() == 0);
    return game;
}

} // namespace

TEST_CASE("a body walking straight through a tesseract crosses four cells and comes home") {
    test::TempDir dir("hyper-walk");
    dir.write("game.json", R"({"startScene": "scenes/main.json", "graphics": "3d"})");
    dir.write("scenes/main.json", kScene);
    dir.write("scripts/walker.lua", kWalker);

    // 40 m is once around: four 10 m cubes.
    auto game = runGame(dir, 81);
    World& world = game->world();
    CHECK(game->scripts().errorCount() == 0);
    CHECK(game->scripts().run("assert(#_G.views == 4 and _G.views[4] == 0)"));

    const Entity walker = world.findByName("walker");
    const HyperBody* body = world.get<HyperBody>(walker);
    REQUIRE(body != nullptr);
    CHECK(body->cell == 0);
    CHECK(length(body->position) < 0.6f);
    CHECK(game->hyper().viewCell() == 0);
    CHECK(world.get<HyperStructure>(world.findByName("space"))->viewCell == 0);
    // The view cell's frame is the world frame.
    CHECK(length(world.get<Transform3D>(walker)->position - body->position) < 1e-4f);

    // The gem stayed in cell 0 and appears where it belongs.
    const Entity gem = world.findByName("gem");
    CHECK(world.get<HyperBody>(gem)->cell == 0);
    CHECK(length(world.get<Transform3D>(gem)->position - Vec3{0.0f, 0.0f, 3.0f}) < 1e-4f);

    // The camera kept looking the way the walker walks.
    const auto* rig = world.get<FirstPersonCamera>(world.findByName("camera"));
    const Vec3 look = rotate(Quat::fromEuler({rig->pitch, rig->yaw, 0.0f}), kForward);
    CHECK(dot(look, world.get<Transform3D>(walker)->forward()) == doctest::Approx(1.0f));

    // The emblem spun 90 degrees a second in xw and drew its edges, vertices, and faces.
    const auto* emblem = world.get<HyperShape>(world.findByName("emblem"));
    REQUIRE(emblem->angles.size() == 6);
    CHECK(std::abs(emblem->angles[2]) > 0.5f);
    const RenderStats3D& stats = game->renderer3D().stats();
    CHECK(stats.submitted >= 32 + 16 + 1);
}

TEST_CASE("bodies in other cells appear through the faces or are parked out of sight") {
    test::TempDir dir("hyper-cells");
    dir.write("game.json", R"({"startScene": "scenes/main.json", "graphics": "3d"})");
    dir.write("scenes/main.json", R"({"entities": [
      {"name": "space", "HyperStructure": {"shape": "tesseract", "viewDepth": 1, "showCells": true,
                                           "rendering": "unfolded"}},
      {"name": "camera", "Transform3D": {}, "Camera3D": {}},
      {"name": "a", "Transform3D": {}, "HyperBody": {"cell": 1}, "MeshRenderer": {}},
      {"name": "b", "Transform3D": {}, "HyperBody": {"cell": 0}, "Script": {"path": "scripts/b.lua"}}
    ]})");
    dir.write("scripts/b.lua", R"(
local B = {}
function B:start()
    -- Find the cell opposite cell 0 (the only one that is not a neighbor).
    local near = {}
    for _, c in ipairs(ndim.neighbors(0)) do near[c] = true end
    for c = 1, ndim.cellCount() - 1 do
        if not near[c] then self.far = c end
    end
    local path = ndim.path(0, self.far)
    assert(#path == 3 and path[1] == 0 and path[3] == self.far)
    local center, normal = ndim.portal(0, path[2])
    assert(math.abs(center.x ^ 2 + center.y ^ 2 + center.z ^ 2 - 25) < 1e-3)
    assert(ndim.portal(0, self.far) == nil)
    assert(ndim.shown(path[2]) and not ndim.shown(self.far))
    ndim.place(self.entity, self.far, {x = 1, y = 2, z = 3})
    assert(ndim.cell(self.entity) == self.far)
    local p = ndim.position(self.entity)
    assert(#p == 4)
    local cell, here = ndim.locate(p)
    assert(cell == self.far and math.abs(here.z - 3) < 1e-4)
    local w = ndim.toWorld(path[2], {x = 0, y = 0, z = 0})
    local back = ndim.toCell(path[2], w)
    assert(math.abs(back.x) + math.abs(back.y) + math.abs(back.z) < 1e-4)
    _G.ok = true
end
return B
)");
    auto game = runGame(dir, 5);
    World& world = game->world();
    CHECK(game->scripts().errorCount() == 0);
    CHECK(game->scripts().run("assert(_G.ok)"));
    const HyperSystem& hyper = game->hyper();
    REQUIRE(hyper.space() != nullptr);
    CHECK(hyper.placements().size() == 7);

    // Cell 1 is next to cell 0, so its body shows one cell over, through the face.
    const Entity a = world.findByName("a");
    REQUIRE(hyper.cellShown(1));
    CHECK(length(world.get<Transform3D>(a)->position) == doctest::Approx(10.0f));
    // The far cell is parked out of sight.
    const Entity b = world.findByName("b");
    const auto cellB = static_cast<std::uint32_t>(world.get<HyperBody>(b)->cell);
    CHECK_FALSE(hyper.cellShown(cellB));
    CHECK(world.get<Transform3D>(b)->position.y < -1000.0f);
    // Edges of the seven shown cubes are drawn, plus the one MeshRenderer.
    CHECK(game->renderer3D().stats().submitted == 7 * 12 + 1);
}

TEST_CASE("with portal rendering, bodies in any cell are drawn through the faces in view") {
    test::TempDir dir("hyper-portals");
    dir.write("game.json", R"({"startScene": "scenes/main.json", "graphics": "3d"})");
    dir.write("scenes/main.json", R"({"entities": [
      {"name": "space", "HyperStructure": {"shape": "tesseract", "viewDepth": 1, "showCells": false}},
      {"name": "camera", "Transform3D": {}, "Camera3D": {}},
      {"name": "near", "Transform3D": {}, "HyperBody": {}, "MeshRenderer": {}},
      {"name": "far", "Transform3D": {}, "HyperBody": {}, "MeshRenderer": {},
       "Script": {"path": "scripts/place.lua"}}
    ]})");
    // Puts "near" in the cell straight ahead (through the -z face) and "far"
    // in the cell opposite cell 0, which is two faces away.
    dir.write("scripts/place.lua", R"(
local P = {}
function P:start()
    local ahead, far
    local near = {}
    for _, c in ipairs(ndim.neighbors(0)) do
        near[c] = true
        local _, normal = ndim.portal(0, c)
        if normal.z < -0.9 then ahead = c end
    end
    for c = 1, ndim.cellCount() - 1 do
        if not near[c] then far = c end
    end
    ndim.place(world.find("near"), ahead, {x = 0, y = 0, z = 0})
    ndim.place(self.entity, far, {x = 0, y = 0, z = 0})
    _G.ok = true
end
return P
)");
    auto game = runGame(dir, 3);
    World& world = game->world();
    CHECK(game->scripts().errorCount() == 0);
    CHECK(game->scripts().run("assert(_G.ok)"));
    // The far cell is out of the unfolded layout, so its body is parked...
    CHECK(world.get<Transform3D>(world.findByName("far"))->position.y < -1000.0f);
    // ...but both bodies are drawn, each clipped to the window it is seen through.
    const Frame3D& frame = game->renderer3D().frame();
    CHECK_FALSE(frame.clipRegions.empty());
    std::size_t clippedInstances = 0;
    for (const Batch3D& batch : frame.batches) {
        if (batch.clipRegion != 0) {
            clippedInstances += batch.instances.size();
        }
    }
    CHECK(clippedInstances >= 2);
}

TEST_CASE("moving a body's Transform3D or its HyperBody moves the other") {
    test::TempDir dir("hyper-sync");
    dir.write("game.json", R"({"startScene": "scenes/main.json", "graphics": "3d"})");
    dir.write("scenes/main.json", R"({"entities": [
      {"name": "space", "HyperStructure": {"shape": "cube", "edgeLength": 4.0, "showCells": false}},
      {"name": "ant", "Transform3D": {}, "HyperBody": {"cell": 0, "position": {"x": 0.0, "y": 0.5, "z": 0.0}}}
    ]})");
    auto game = runGame(dir, 2);
    World& world = game->world();
    HyperSystem& hyper = game->hyper();
    const Entity ant = world.findByName("ant");
    CHECK(world.get<Transform3D>(ant)->position.y == doctest::Approx(0.5f));

    // A walk over the edge of a cube's face lands on the next face, still 0.5 m up.
    world.get<Transform3D>(ant)->position = {0.0f, 0.5f, -3.0f};
    const HyperStepResult step = hyper.step(world, 1.0f / 60.0f);
    CHECK(world.get<HyperBody>(ant)->cell != 0);
    CHECK(world.get<HyperBody>(ant)->position.y == doctest::Approx(0.5f));
    // The next face is laid out beside the first, so in the world it did not jump.
    CHECK(step.jumps.empty());
    CHECK(length(world.get<Transform3D>(ant)->position - Vec3{0.0f, 0.5f, -3.0f}) < 1e-4f);
    CHECK_FALSE(step.rebased); // no observer

    // Editing the HyperBody moves the Transform3D.
    world.get<HyperBody>(ant)->cell = 0;
    world.get<HyperBody>(ant)->position = {1.0f, 0.25f, 0.0f};
    hyper.sync(world);
    CHECK(length(world.get<Transform3D>(ant)->position - Vec3{1.0f, 0.25f, 0.0f}) < 1e-5f);
}

namespace {

// A walker heading -z at a wormhole mouth two meters ahead; the other mouth
// is elsewhere in the same cell, facing +x.
constexpr const char* kWormholeScene = R"({"entities": [
  {"name": "space", "HyperStructure": {"shape": "tesseract", "edgeLength": 10.0,
                                       "observer": "walker", "showCells": false}},
  {"name": "camera", "Transform3D": {}, "Camera3D": {},
   "FirstPersonCamera": {"follow": "walker"}},
  {"name": "walker", "Transform3D": {}, "HyperBody": {"cell": 0},
   "Script": {"path": "scripts/walker.lua"}},
  {"name": "mouthA", "Transform3D": {}, "Wormhole": {"target": "mouthB", "width": 2.0, "height": 3.0},
   "HyperBody": {"position": {"x": 0.0, "y": 0.0, "z": -2.0}, "crossesCells": false}},
  {"name": "mouthB", "Transform3D": {}, "Wormhole": {},
   "HyperBody": {"position": {"x": 1.0, "y": 0.0, "z": 3.0}, "rotation": {"x": 0.0, "y": 90.0, "z": 0.0},
                 "crossesCells": false}},
  {"name": "gem", "Transform3D": {}, "HyperBody": {"position": {"x": 3.0, "y": 0.0, "z": 3.0},
                                                    "crossesCells": false},
   "MeshRenderer": {"mesh": "sphere"}}
]})";

constexpr const char* kWormholeWalker = R"(
local W = {}
function W:start()
    local throat = ndim.throat(world.find("mouthA"), 8)
    assert(#throat == 8 and #throat[1] == 4)
    local back = ndim.throat(world.find("mouthB"), 8)
    assert(math.abs(back[1][1] - throat[8][1]) < 1e-6) -- from this mouth to the other
    assert(ndim.throat(self.entity) == nil)
end
function W:update(dt)
    local t = world.get(self.entity, "Transform3D")
    local f = math3d.forward(t.rotation)
    world.set(self.entity, "Transform3D", {position = {
        x = t.position.x + f.x * 0.5, y = t.position.y + f.y * 0.5, z = t.position.z + f.z * 0.5}})
end
return W
)";

std::unique_ptr<Game> runWormholeGame(const char* name, int frames) {
    test::TempDir dir(name);
    dir.write("game.json", R"({"startScene": "scenes/main.json", "graphics": "3d"})");
    dir.write("scenes/main.json", kWormholeScene);
    dir.write("scripts/walker.lua", kWormholeWalker);
    return runGame(dir, frames);
}

} // namespace

TEST_CASE(
    "a wormhole carries a body to another place in the same cell, turning it and its camera") {
    auto game = runWormholeGame("hyper-wormhole-walk", 8);
    World& world = game->world();
    CHECK(game->scripts().errorCount() == 0);
    REQUIRE(game->hyper().wormholes().size() == 1);

    // Into A heading -z, out of B heading +x, still in cell 0.
    const Entity walker = world.findByName("walker");
    const HyperBody* body = world.get<HyperBody>(walker);
    CHECK(body->cell == 0);
    CHECK(body->position.z == doctest::Approx(3.0f).epsilon(1e-3));
    CHECK(body->position.x > 1.4f);
    CHECK(game->hyper().viewCell() == 0);
    const Vec3 heading = world.get<Transform3D>(walker)->forward();
    CHECK(heading.x == doctest::Approx(1.0f).epsilon(1e-3));
    const auto* rig = world.get<FirstPersonCamera>(world.findByName("camera"));
    const Vec3 look = rotate(Quat::fromEuler({rig->pitch, rig->yaw, 0.0f}), kForward);
    CHECK(dot(look, heading) == doctest::Approx(1.0f).epsilon(1e-3));
}

TEST_CASE("looking at a wormhole mouth draws what lies past the other mouth and cuts a hole") {
    auto game = runWormholeGame("hyper-wormhole-view", 2);
    CHECK(game->scripts().errorCount() == 0);
    const Frame3D& frame = game->renderer3D().frame();
    // The camera looks straight at mouth A: the direct view has a hole in it,
    // and the gem (in front of B) is also drawn through A, clipped.
    bool holed = false;
    for (const ClipRegion3D& region : frame.clipRegions) {
        holed = holed || (region.planes.empty() && region.holes.size() == 1);
    }
    CHECK(holed);
    std::size_t gemDraws = 0;
    for (const Batch3D& batch : frame.batches) {
        gemDraws += batch.instances.size();
    }
    CHECK(gemDraws >= 2 + 8); // the gem twice, and each mouth's rim
}

namespace {

// No HyperStructure: one ordinary, boundless 3D world folded by a wormhole.
// The walker heads -z at mouth A two meters ahead; mouth B is 60 meters away,
// facing +x, with no rim, so the fold is invisible.
constexpr const char* kFoldedScene = R"({"entities": [
  {"name": "sun", "Transform3D": {"rotation": {"x": -50.0, "y": 30.0, "z": 0.0}}, "DirectionalLight": {}},
  {"name": "camera", "Transform3D": {}, "Camera3D": {},
   "FirstPersonCamera": {"follow": "walker"}},
  {"name": "walker", "Transform3D": {}, "Script": {"path": "scripts/walker.lua"}},
  {"name": "mouthA", "Transform3D": {"position": {"x": 0.0, "y": 0.0, "z": -2.0}},
   "Wormhole": {"target": "mouthB", "width": 2.0, "height": 3.0, "showRim": false}},
  {"name": "mouthB", "Transform3D": {"position": {"x": 60.0, "y": 0.0, "z": -20.0},
                                     "rotation": {"x": 0.0, "y": 90.0, "z": 0.0}},
   "Wormhole": {"showRim": false}},
  {"name": "gem", "Transform3D": {"position": {"x": 62.0, "y": 0.0, "z": -20.0}},
   "MeshRenderer": {"mesh": "sphere"}}
]})";

constexpr const char* kFoldedWalker = R"(
local W = {}
function W:start()
    local throat = ndim.throat(world.find("mouthA"), 8)
    assert(#throat == 8 and #throat[1] == 4)
    assert(math.abs(throat[1][4]) < 1e-6 and throat[4][4] > 0) -- out along the hidden axis
end
function W:update(dt)
    local t = world.get(self.entity, "Transform3D")
    local f = math3d.forward(t.rotation)
    world.set(self.entity, "Transform3D", {position = {
        x = t.position.x + f.x * 0.5, y = t.position.y + f.y * 0.5, z = t.position.z + f.z * 0.5}})
end
return W
)";

std::unique_ptr<Game> runFoldedGame(const char* name, int frames) {
    test::TempDir dir(name);
    dir.write("game.json", R"({"startScene": "scenes/main.json", "graphics": "3d"})");
    dir.write("scenes/main.json", kFoldedScene);
    dir.write("scripts/walker.lua", kFoldedWalker);
    return runGame(dir, frames);
}

} // namespace

TEST_CASE("in a plain 3D scene a wormhole is an invisible fold to somewhere far away") {
    auto game = runFoldedGame("hyper-folded-walk", 8);
    World& world = game->world();
    CHECK(game->scripts().errorCount() == 0);
    CHECK(game->hyper().space() == nullptr);
    REQUIRE(game->hyper().wormholes().size() == 1);
    const Entity walker = world.findByName("walker");
    CHECK(game->hyper().observer(world) == walker);

    // Into A heading -z, out of B 60 meters away heading +x.
    const Transform3D& t = *world.get<Transform3D>(walker);
    CHECK(t.position.x > 60.0f);
    CHECK(t.position.z == doctest::Approx(-20.0f).epsilon(1e-3));
    const Vec3 heading = t.forward();
    CHECK(heading.x == doctest::Approx(1.0f).epsilon(1e-3));
    const auto* rig = world.get<FirstPersonCamera>(world.findByName("camera"));
    const Vec3 look = rotate(Quat::fromEuler({rig->pitch, rig->yaw, 0.0f}), kForward);
    CHECK(dot(look, heading) == doctest::Approx(1.0f).epsilon(1e-3));
}

TEST_CASE("in a plain 3D scene, looking at a mouth shows what lies past the other one") {
    auto game = runFoldedGame("hyper-folded-view", 2);
    CHECK(game->scripts().errorCount() == 0);
    const Frame3D& frame = game->renderer3D().frame();
    bool holed = false;
    for (const ClipRegion3D& region : frame.clipRegions) {
        holed = holed || (region.planes.empty() && region.holes.size() == 1);
    }
    CHECK(holed);
    std::size_t gemDraws = 0;
    for (const Batch3D& batch : frame.batches) {
        gemDraws += batch.instances.size();
    }
    CHECK(gemDraws == 1); // only through A (the gem itself is out of view); no rims
    // What is seen through A is lit where it really is, past B.
    const ClipRegion3D* through = nullptr;
    for (const ClipRegion3D& region : frame.clipRegions) {
        through = region.planes.empty() ? through : &region;
    }
    REQUIRE(through != nullptr);
    const Vec3 lit = transformPoint(through->lightFrom, {0.0f, 0.0f, -3.0f});
    CHECK(length(lit - Vec3{61.0f, 0.0f, -20.0f}) < 1e-3f);
    // The far end, 60 meters off, has its own shadow map with the gem in it.
    CHECK(through->farShadow);
    CHECK(frame.farShadow);
    std::size_t farCasters = 0;
    for (const Batch3D& batch : frame.farShadowBatches) {
        farCasters += batch.instances.size();
    }
    CHECK(farCasters >= 1);
}
