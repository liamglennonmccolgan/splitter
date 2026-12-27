// Terrain in a world: files, splines, foliage, bodies, paths, and drawing.
#include "TestUtil.hpp"
#include "render/TerrainScene.hpp"

#include <splitter/assets/AssetManager.hpp>
#include <splitter/ecs/Hierarchy.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/fluid/FluidSystem.hpp>
#include <splitter/nav/Navigation.hpp>
#include <splitter/physics/Physics.hpp>
#include <splitter/render/Components3D.hpp>
#include <splitter/spline/Spline.hpp>
#include <splitter/terrain/TerrainBrush.hpp>
#include <splitter/terrain/TerrainFile.hpp>
#include <splitter/terrain/TerrainSystem.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

using namespace splitter;

namespace {

constexpr float kDt = 1.0f / 60.0f;

/// A 64 x 64 m terrain and what is needed to use it.
struct Land {
    test::TempDir dir;
    AssetManager assets;
    TerrainSystem terrains;
    World world;
    Entity ground;

    explicit Land(const std::string& name, TerrainData data = TerrainData(64, 64, 1.0f))
        : dir(name), assets(dir.path()), terrains(assets, true) {
        terrains.setFile("land.terrain.json", std::move(data));
        ground = world.create("ground");
        world.add<Transform3D>(ground);
        world.add<Terrain>(ground).file = "land.terrain.json";
        world.add<MeshRenderer>(ground);
        world.add<Collider>(ground).shape = "mesh";
        terrains.update(world);
    }
    TerrainData& data() { return world.get<TerrainGround>(ground)->data; }
    void edit(const std::function<void(TerrainData&)>& change) {
        CHECK(terrains.edit(world, ground, change));
        terrains.update(world);
    }
    Entity child(const char* name) {
        const Entity e = world.create(name);
        world.add<Transform3D>(e);
        CHECK(world.setParent(e, ground));
        return e;
    }
    Entity road(std::vector<Vec3> points) {
        const Entity e = world.create("road");
        world.add<Transform3D>(e);
        world.add<Spline>(e).points = std::move(points);
        world.add<SplineTerrain>(e);
        return e;
    }
};

Entity ballAt(World& world, Vec3 position) {
    const Entity e = world.create("ball");
    world.add<Transform3D>(e).position = position;
    Collider c;
    c.shape = "sphere";
    c.radius = 0.5f;
    world.add<Collider>(e, c);
    world.add<RigidBody>(e);
    return e;
}

} // namespace

TEST_CASE("a spline shapes the ground under it, and gives it back") {
    TerrainData hills(64, 64, 1.0f);
    terrain::roughen(hills, {{0.0f, 0.0f}, 100.0f, 1.0f}, 4.0f, 12.0f);
    Land land("terrain-spline", hills);
    CHECK(land.data().sameAs(hills));
    const Entity road = land.road({{-30, 6, 0}, {30, 8, 0}});
    land.world.get<SplineTerrain>(road)->paint = {"gravel"};
    land.terrains.update(land.world);
    for (float x = -28.0f; x < 28.0f; x += 1.7f) {
        const float height = 7.0f + x / 30.0f;
        for (const float z : {-2.0f, 0.0f, 1.9f}) { // flat to the very edge
            CHECK(land.data().heightAt(x, z) == doctest::Approx(height).epsilon(0.002));
        }
        CHECK(land.data().heightAt(x, 20.0f) == hills.heightAt(x, 20.0f));
        CHECK(land.data().maskAt(land.data().maskIndex("gravel"), x, 0.0f) ==
              doctest::Approx(1.0f));
    }
    // Digging a crater goes on under the road.
    land.edit([](TerrainData& data) { terrain::raise(data, {{0, 0}, 10.0f, 1.0f}, -5.0f); });
    CHECK(land.data().heightAt(0.0f, 0.0f) == doctest::Approx(7.0f).epsilon(0.002));
    CHECK(land.data().heightAt(0.0f, 9.0f) < hills.heightAt(0.0f, 9.0f) - 4.0f);
    // Only cutting leaves low ground alone; only filling leaves high ground alone.
    land.world.get<SplineTerrain>(road)->mode = "lower";
    land.terrains.update(land.world);
    CHECK(land.data().heightAt(0.0f, 0.0f) < 3.0f);
    land.world.get<SplineTerrain>(road)->mode = "none";
    land.terrains.update(land.world);
    CHECK(land.data().height(5, 32) == hills.height(5, 32));
    CHECK(land.data().maskIndex("gravel") >= 0);
    land.world.destroy(road);
    land.terrains.update(land.world);
    CHECK(land.data().height(5, 32) == hills.height(5, 32));
    CHECK(land.data().maskIndex("gravel") < 0);
}

TEST_CASE("a closed spline can level everything inside it") {
    Land land("terrain-fill");
    const Entity yard = land.road({{-15, 3, -15}, {15, 3, -15}, {15, 3, 15}, {-15, 3, 15}});
    Spline& s = *land.world.get<Spline>(yard);
    s.mode = "corner";
    s.closed = true;
    land.terrains.update(land.world);
    CHECK(land.data().heightAt(0.0f, 0.0f) == doctest::Approx(0.0f));
    land.world.get<SplineTerrain>(yard)->fill = true;
    land.terrains.update(land.world);
    CHECK(land.data().heightAt(0.0f, 0.0f) == doctest::Approx(3.0f));
    CHECK(land.data().heightAt(14.0f, -14.0f) == doctest::Approx(3.0f));
    CHECK(land.data().heightAt(25.0f, 0.0f) == doctest::Approx(0.0f));
}

TEST_CASE("terrain files reload while a game runs, and save from memory") {
    Land land("terrain-files");
    land.terrains.setFile("land.terrain.json", [] {
        TerrainData data(64, 64, 1.0f);
        terrain::raise(data, {{0, 0}, 8.0f, 0.5f}, 4.0f);
        return data;
    }());
    std::string error;
    REQUIRE_MESSAGE(land.terrains.saveFile("land.terrain.json", &error), error);
    land.terrains.update(land.world);
    CHECK(land.data().heightAt(0.0f, 0.0f) == doctest::Approx(4.0f));
    // Someone paints a new height map.
    TerrainData other(64, 64, 1.0f);
    terrain::raise(other, {{20, 20}, 5.0f, 0.5f}, 2.0f);
    for (const auto& file : saveTerrain(other, "land.terrain.json")) {
        land.dir.write(file.assetPath, file.bytes);
        land.dir.touchLater(file.assetPath);
    }
    land.assets.pollChanges();
    land.terrains.update(land.world);
    CHECK(land.data().heightAt(0.0f, 0.0f) == doctest::Approx(0.0f));
    CHECK(land.data().heightAt(20.0f, 20.0f) == doctest::Approx(2.0f));
    // Without its file there is no ground.
    land.world.get<Terrain>(land.ground)->file = "missing.terrain.json";
    land.terrains.update(land.world);
    CHECK_FALSE(land.world.has<TerrainGround>(land.ground));
}

TEST_CASE("asking about the ground works in world space") {
    TerrainData slope(64, 64, 1.0f);
    for (int z = 0; z <= 64; ++z) {
        for (int x = 0; x <= 64; ++x) {
            slope.setHeight(x, z, static_cast<float>(x) * 0.5f);
        }
    }
    Land land("terrain-ask", slope);
    Transform3D& t = *land.world.get<Transform3D>(land.ground);
    t.position = {100, 10, 0};
    t.scale = {2, 1, 2};
    auto hit = terrainAt(land.world, {100, -50, 3});
    REQUIRE(hit.has_value());
    CHECK(hit->terrain == land.ground);
    CHECK(hit->position.y == doctest::Approx(26.0f));
    CHECK(hit->normal.x == doctest::Approx(-0.2425f).epsilon(0.01)); // 1 up for 4 across
    CHECK_FALSE(terrainAt(land.world, {0, 0, 0}).has_value());
    hit = raycastTerrain(land.world, {{100, 40, 0}, {0, -1, 0}}, 100.0f);
    REQUIRE(hit.has_value());
    CHECK(hit->distance == doctest::Approx(14.0f));
}

TEST_CASE("foliage follows its mask and rules, and an edit moves only what is near") {
    TerrainData data(64, 64, 1.0f);
    terrain::paint(data, "meadow", {{-16, 0}, 10.0f, 1.0f}, 1.0f, 1.0f);
    terrain::paint(data, "path", {{-16, 0}, 3.0f, 1.0f}, 1.0f, 1.0f);
    Foliage grass;
    grass.density = 4.0f;
    std::size_t everywhere = 0;
    for (int z = 0; z < 2; ++z) {
        for (int x = 0; x < 2; ++x) {
            everywhere += foliageOn(data, grass, -1, x, z).size();
        }
    }
    CHECK(everywhere == doctest::Approx(4.0 * 64 * 64).epsilon(0.02));
    grass.mask = "meadow";
    grass.avoid = {"path"};
    const auto copies = foliageOn(data, grass, -1, 0, 0);
    CHECK(copies.size() > 200);
    for (const FoliageCopy& c : copies) {
        const float away = std::hypot(c.position.x + 16.0f, c.position.z);
        CHECK(away < 11.5f);
        CHECK(away > 1.5f);
        CHECK(c.scale >= 0.8f);
        CHECK(c.scale <= 1.2f);
    }
    CHECK(foliageOn(data, grass, -1, 1, 0).empty());

    // A hill elsewhere leaves them alone; one here lifts only what is on it.
    const std::uint64_t id = foliageId(data, grass, -1, 0, 0);
    terrain::raise(data, {{12, -12}, 5.0f, 0.5f}, 1.0f); // in the next tile, not at its edge
    CHECK(foliageId(data, grass, -1, 0, 0) == id);
    terrain::raise(data, {{-10, -4}, 2.0f, 0.5f}, 0.5f);
    CHECK(foliageId(data, grass, -1, 0, 0) != id);
    const auto after = foliageOn(data, grass, -1, 0, 0);
    int moved = 0;
    for (const FoliageCopy& c : copies) {
        const auto same = std::ranges::find_if(after, [&](const FoliageCopy& a) {
            return a.position == c.position && a.rotation == c.rotation && a.scale == c.scale;
        });
        moved += same == after.end();
    }
    CHECK(moved > 0);
    CHECK(moved < 90);
    grass.mask = "no such mask";
    CHECK(foliageOn(data, grass, -1, 0, 0).empty());
    CHECK(foliageOn(data, Foliage{}, data.maskIndex("meadow"), 0, 0).size() < 900); // holes
}

TEST_CASE("steep ground takes its own layer and no plants") {
    TerrainData data(64, 64, 1.0f);
    for (int z = 0; z <= 64; ++z) {
        for (int x = 32; x <= 64; ++x) {
            data.setHeight(x, z, static_cast<float>(x - 32) * 2.0f); // 63 degrees
        }
    }
    TerrainLayer rock;
    rock.minSlope = degreesToRadians(40.0f);
    const TerrainRule rule = ruleOf(rock, data);
    CHECK(rule.at(data, 10, 10) == 0.0f);
    CHECK(rule.at(data, 50, 10) == doctest::Approx(1.0f));
    rock.maxHeight = 20.0f;
    CHECK(ruleOf(rock, data).at(data, 60, 10) == 0.0f);
    CHECK(foliageOn(data, Foliage{}, -1, 1, 0).empty());
    CHECK(foliageOn(data, Foliage{}, -1, 0, 0).size() > 800);
}

TEST_CASE("bodies rest on terrain, fall when it is dug away, and drop through holes") {
    Land land("terrain-physics");
    PhysicsWorld physics;
    const Entity ball = ballAt(land.world, {10.2f, 1.0f, 10.3f});
    const auto settle = [&] {
        for (int i = 0; i < 150; ++i) {
            physics.step(land.world, kDt);
        }
        return land.world.get<Transform3D>(ball)->position.y;
    };
    CHECK(settle() == doctest::Approx(0.5f).epsilon(0.05));
    // Asleep by now; the ground going away wakes it.
    land.edit([](TerrainData& data) { terrain::raise(data, {{10, 10}, 9.0f, 0.9f}, -3.0f); });
    CHECK(settle() == doctest::Approx(-2.5f).epsilon(0.05));
    const auto hit = physics.raycast({10, 20, 10}, {0, -1, 0}, 50.0f, ball);
    REQUIRE(hit.has_value());
    CHECK(hit->entity == land.ground);
    CHECK(hit->point.y == doctest::Approx(-3.0f).epsilon(0.01));
    land.edit([](TerrainData& data) {
        terrain::paint(data, "holes", {{10, 10}, 5.0f, 1.0f}, 1.0f, 1.0f);
    });
    CHECK_FALSE(physics.raycast({30, 20, 30}, {0, 1, 0}, 5.0f).has_value());
    CHECK(settle() < -8.0f);
}

TEST_CASE("water flows into terrain that is dug away under it") {
    Land land("splitter_terrain_water_test");
    const Entity lake = land.world.create("lake");
    land.world.add<Transform3D>(lake).position = {10, 0.5f, 10};
    Water& water = land.world.add<Water>(lake);
    water.size = {8, 8};
    water.depth = 3.0f;
    PhysicsWorld physics;
    FluidSystem fluids;
    const auto depth = [&](int steps) {
        for (int i = 0; i < steps; ++i) {
            physics.step(land.world, kDt);
            FluidWorlds worlds;
            worlds.solids3D = &physics.fluidSolids();
            fluids.step(land.world, worlds, kDt);
        }
        const WaterGrid& grid = fluids.water(lake)->grid;
        return grid.sample(4.0f, 4.0f).depth;
    };
    CHECK(depth(60) == doctest::Approx(0.5f).epsilon(0.02));
    land.edit([](TerrainData& data) { terrain::raise(data, {{10, 10}, 3.0f, 0.5f}, -2.0f); });
    CHECK(depth(120) > 1.5f);
}

TEST_CASE("the solid surface is the one asked about, on a moved, turned, scaled terrain") {
    TerrainData hills(50, 70, 0.7f); // not a whole number of tiles
    terrain::roughen(hills, {{0.0f, 0.0f}, 100.0f, 1.0f}, 4.0f, 6.0f);
    terrain::paint(hills, "holes", {{5, 5}, 3.0f, 1.0f}, 1.0f, 1.0f);
    Land land("terrain-exact", hills);
    Transform3D& t = *land.world.get<Transform3D>(land.ground);
    t.position = {5, 3, -7};
    t.rotation = Quat::axisAngle(kUp, 0.6f);
    t.scale = {1.5f, 2.0f, 1.2f};
    PhysicsWorld physics;
    physics.step(land.world, kDt);
    int hits = 0;
    int misses = 0;
    for (float x = -30.0f; x < 35.0f; x += 1.37f) {
        for (float z = -35.0f; z < 30.0f; z += 1.91f) {
            const Ray ray{{x, 60, z}, {0, -1, 0}};
            const auto solid = physics.raycast(ray.origin, ray.direction, 120.0f);
            const auto asked = raycastTerrain(land.world, ray, 120.0f);
            misses += solid.has_value() != asked.has_value();
            if (solid && asked) {
                ++hits;
                misses += std::abs(solid->point.y - asked->position.y) > 0.01f;
            }
        }
    }
    CHECK(hits > 500);
    CHECK(misses == 0);
}

TEST_CASE("no ray slips between the triangles of solid terrain") {
    Land land("terrain-seams");
    PhysicsWorld physics;
    physics.step(land.world, kDt);
    int cast = 0;
    int missed = 0;
    // Aimed exactly at grid corners and edges, tile borders (x and z of 0)
    // among them, and along the grid's lines and diagonals.
    for (const Vec3 toward : {Vec3{-1, -1, -1}, Vec3{0, -1, 0}, Vec3{-1, -1, 0}, Vec3{0, -1, -1},
                              Vec3{1, -1, -1}, Vec3{-0.3f, -1, 0.7f}}) {
        const Vec3 direction = normalize(toward);
        for (int x = -16; x <= 16; ++x) {
            for (int z = -16; z <= 16; ++z) {
                for (const float height : {13.38f, 16.45f, 23.1f}) {
                    const Vec3 at{static_cast<float>(x) * 0.5f, 0.0f, static_cast<float>(z) * 0.5f};
                    const Vec3 from = at + direction * (height / direction.y);
                    const auto hit = physics.raycast(from, direction, 500.0f);
                    ++cast;
                    missed += !hit || hit->entity != land.ground ||
                              distance(hit->point, at) > 0.02f || hit->normal.y < 0.99f;
                }
            }
        }
    }
    CHECK(cast == 6 * 33 * 33 * 3);
    CHECK(missed == 0);

    // What stands on the ground, or under a hole in it, is still hit first.
    const Entity ball = ballAt(land.world, {4.0f, 0.5f, 4.0f});
    land.edit([](TerrainData& data) {
        terrain::paint(data, "holes", {{-8.0f, -8.0f}, 3.0f, 1.0f}, 1.0f, 1.0f);
    });
    land.world.get<Terrain>(land.ground)->holes = "holes";
    physics.step(land.world, kDt);
    const auto top = physics.raycast({4.0f, 10.0f, 4.0f}, {0, -1, 0}, 100.0f);
    REQUIRE(top.has_value());
    CHECK(top->entity == ball);
    CHECK_FALSE(physics.raycast({-8.0f, 10.0f, -8.0f}, {0, -1, 0}, 100.0f).has_value());
    CHECK_FALSE(physics.raycast({4.0f, 10.0f, 0.0f}, {0, -1, 0}, 100.0f, land.ground).has_value());
}

TEST_CASE("solid foliage blocks bodies wherever its copies stand") {
    Land land("terrain-trees");
    const Entity trees = land.child("trees");
    Foliage& f = land.world.add<Foliage>(trees);
    f.density = 0.02f;
    Collider trunk;
    trunk.shape = "cylinder";
    trunk.radius = 0.3f;
    trunk.height = 4.0f;
    trunk.offset = {0, 2, 0};
    land.world.add<Collider>(trees, trunk);
    PhysicsWorld physics;
    physics.step(land.world, kDt);
    std::vector<FoliageCopy> copies;
    for (int i = 0; i < 4; ++i) {
        const auto tile = foliageOn(land.data(), f, -1, i % 2, i / 2);
        copies.insert(copies.end(), tile.begin(), tile.end());
    }
    REQUIRE(copies.size() > 40);
    const auto standing = [&] {
        return std::ranges::count_if(copies, [&](const FoliageCopy& c) {
            const auto hit = physics.raycast(c.position + Vec3{0, 20, 0}, {0, -1, 0}, 30.0f);
            return hit && hit->entity == trees &&
                   std::abs(hit->point.y - c.position.y - 4.0f * c.scale) < 0.01f;
        });
    };
    CHECK(standing() == static_cast<std::ptrdiff_t>(copies.size()));
    // Cut down the ones in the middle.
    f.avoid = {"cleared"};
    land.edit([](TerrainData& data) {
        terrain::paint(data, "cleared", {{0, 0}, 20.0f, 1.0f}, 1.0f, 1.0f);
    });
    physics.step(land.world, kDt);
    const auto gone = std::ranges::count_if(copies, [](const FoliageCopy& c) {
        return std::hypot(c.position.x, c.position.z) < 19.0f;
    });
    CHECK(gone > 5);
    CHECK(standing() <= static_cast<std::ptrdiff_t>(copies.size()) - gone);
    CHECK(standing() > 10);
}

TEST_CASE("paths cross terrain, go around steep ground and trees, and follow edits") {
    Land land("terrain-nav");
    registerNavComponents(land.world.registry());
    NavWorld nav;
    nav.update(land.world);
    REQUIRE(nav.ready());
    auto path = nav.findPath({-20, 0, 0}, {20, 0, 0});
    REQUIRE(path);
    CHECK(path->size() == 2);
    const auto widest = [](const std::vector<Vec3>& points) {
        float z = 0.0f;
        for (const Vec3 p : points) {
            z = std::max(z, std::abs(p.z));
        }
        return z;
    };
    const auto settle = [&] { nav.update(land.world); };
    // A steep ridge across the way, 20 m long.
    land.edit([](TerrainData& data) {
        for (int z = 22; z <= 42; ++z) {
            data.setHeight(32, z, 6.0f);
        }
    });
    settle();
    path = nav.findPath({-20, 0, 0}, {20, 0, 0});
    REQUIRE(path);
    CHECK(widest(*path) > 9.0f);
    // Gone again, but now there is a thicket with one gap.
    land.edit([](TerrainData& data) {
        for (int z = 22; z <= 42; ++z) {
            data.setHeight(32, z, 0.0f);
        }
        terrain::paint(data, "thicket", {{0, 0}, 12.0f, 1.0f}, 1.0f, 1.0f);
    });
    const Entity trees = land.child("trees");
    Foliage& f = land.world.add<Foliage>(trees);
    f.mask = "thicket";
    f.density = 2.0f;
    Collider trunk;
    trunk.shape = "cylinder";
    trunk.radius = 0.4f;
    trunk.height = 4.0f;
    trunk.offset = {0, 2, 0};
    land.world.add<Collider>(trees, trunk);
    settle();
    path = nav.findPath({-20, 0, 0}, {20, 0, 0});
    REQUIRE(path);
    CHECK(widest(*path) > 9.0f);
}

TEST_CASE("terrain meshes meet at tile edges, coarsen by steps, and skip holes") {
    TerrainData data(64, 32, 1.0f);
    terrain::roughen(data, {{0.0f, 0.0f}, 100.0f, 1.0f}, 3.0f, 8.0f);
    const MeshData fine = detail::terrainTileMesh(data, -1, 0, 0, 1, nullptr);
    CHECK(fine.vertices.size() == 33 * 33 + 4 * 33);
    CHECK(fine.triangleCount() == 32 * 32 * 2 + 4 * 32 * 2);
    int down = 0;
    for (std::size_t i = 0; i < 32u * 32u * 6u; i += 3) {
        const Vec3 a = fine.vertices[fine.indices[i]].position;
        const Vec3 b = fine.vertices[fine.indices[i + 1]].position;
        const Vec3 c = fine.vertices[fine.indices[i + 2]].position;
        down += cross(b - a, c - a).y <= 0.0f;
    }
    CHECK(down == 0);
    const MeshData coarse = detail::terrainTileMesh(data, -1, 1, 0, 8, nullptr);
    CHECK(coarse.triangleCount() == 4 * 4 * 2 + 4 * 4 * 2);
    CHECK(coarse.vertices[0].position == fine.vertices[32].position);
    const int holes = data.addMask("holes");
    data.setMask(holes, 5, 5, 1.0f);
    const MeshData holed = detail::terrainTileMesh(data, holes, 0, 0, 1, nullptr);
    CHECK(holed.triangleCount() == 32 * 32 * 2 - 6);
    // A layer has triangles only where it shows.
    terrain::paint(data, "path", {{-16, 0}, 4.0f, 1.0f}, 1.0f, 1.0f);
    TerrainLayer path;
    path.mask = "path";
    const TerrainRule rule = ruleOf(path, data);
    const MeshData layer = detail::terrainTileMesh(data, -1, 0, 0, 1, &rule);
    CHECK(layer.triangleCount() > 60);
    CHECK(layer.triangleCount() < 200);
    std::size_t bare = 0;
    for (std::size_t i = 0; i < layer.indices.size(); i += 3) {
        bare += layer.vertices[layer.indices[i]].uv.x + layer.vertices[layer.indices[i + 1]].uv.x +
                    layer.vertices[layer.indices[i + 2]].uv.x <=
                0.0f;
    }
    CHECK(bare == 0);
}
