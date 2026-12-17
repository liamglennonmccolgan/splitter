// Editor cameras and picking, which the scene view's controls are built on.
#include <splitter/camera/CameraRigs.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/editor/EditorCamera.hpp>
#include <splitter/editor/Picking.hpp>
#include <splitter/render/Components.hpp>
#include <splitter/render/Components3D.hpp>

#include <doctest/doctest.h>

using namespace splitter;

TEST_CASE("the 2D editor camera zooms about the cursor and pans with the mouse") {
    EditorCamera2D cam;
    cam.center = {10.0f, 5.0f};
    cam.viewHeight = 10.0f;
    const Vec2 viewport{800.0f, 600.0f};
    const Vec2 cursor{600.0f, 150.0f};
    const Vec2 under = cam.screenToWorld(cursor, viewport);
    cam.zoomAt(3.0f, cursor, viewport);
    CHECK(cam.viewHeight < 10.0f);
    const Vec2 after = cam.screenToWorld(cursor, viewport);
    CHECK(after.x == doctest::Approx(under.x));
    CHECK(after.y == doctest::Approx(under.y));

    // Dragging 60 pixels right moves the world (and the point under the mouse) with it.
    const Vec2 grabbed = cam.screenToWorld({400.0f, 300.0f}, viewport);
    cam.pan({60.0f, -30.0f}, viewport);
    const Vec2 now = cam.screenToWorld({460.0f, 270.0f}, viewport);
    CHECK(now.x == doctest::Approx(grabbed.x));
    CHECK(now.y == doctest::Approx(grabbed.y));
    const Vec2 back = cam.worldToScreen(now, viewport);
    CHECK(back.x == doctest::Approx(460.0f));
}

TEST_CASE("the 3D editor camera starts where a rig would put the game camera") {
    World world;
    const Entity hero = world.create("hero");
    world.add<Transform3D>(hero).position = {4.0f, 0.0f, -2.0f};
    const Entity camera = world.create("camera");
    world.add<Transform3D>(camera);
    world.add<Camera3D>(camera).orthographic = true;
    OrbitCamera rig;
    rig.target = "hero";
    rig.distance = 18.0f;
    world.add<OrbitCamera>(camera, rig);

    EditorCamera3D cam;
    cam.matchSceneCamera(world);
    CHECK(cam.orthographic);
    CHECK(cam.focus.x == doctest::Approx(4.0f));
    CHECK(cam.distance == doctest::Approx(18.0f));
    CHECK(cam.forward().y < 0.0f); // looking down at the hero

    // The middle of the view looks at the focus.
    const Vec2 viewport{1000.0f, 500.0f};
    const auto center = cam.worldToScreen(cam.focus, viewport);
    REQUIRE(center.has_value());
    CHECK(center->x == doctest::Approx(500.0f).epsilon(0.01));
    CHECK(center->y == doctest::Approx(250.0f).epsilon(0.01));

    // Framing a box centers it; zooming changes the distance.
    cam.frame(Aabb{{9.0f, 0.0f, 9.0f}, {11.0f, 2.0f, 11.0f}});
    CHECK(cam.focus.x == doctest::Approx(10.0f));
    const float d = cam.distance;
    cam.zoom(2.0f);
    CHECK(cam.distance < d);
}

TEST_CASE("a free 3D camera keeps its eye and direction in the editor") {
    World world;
    const Entity camera = world.create("camera");
    auto& t = world.add<Transform3D>(camera);
    t.position = {0.0f, 6.0f, 10.0f};
    t.rotation = Quat::fromEuler({degreesToRadians(-30.0f), 0.0f, 0.0f});
    world.add<Camera3D>(camera);
    EditorCamera3D cam;
    cam.matchSceneCamera(world);
    CHECK(cam.eye().y == doctest::Approx(6.0f).epsilon(0.001));
    CHECK(cam.eye().z == doctest::Approx(10.0f).epsilon(0.001));
    CHECK(cam.pitch == doctest::Approx(degreesToRadians(-30.0f)));
}

TEST_CASE("2D picking takes the top-most sprite, and markers win") {
    World world;
    const Entity back = world.create("back");
    world.add<Transform2D>(back);
    world.add<Sprite>(back).size = {4.0f, 4.0f};
    const Entity front = world.create("front");
    world.add<Transform2D>(front).position = {1.0f, 0.0f};
    world.add<Sprite>(front).layer = 5;
    const Entity map = world.create("map");
    world.add<Transform2D>(map).position = {-10.0f, 10.0f};
    auto& tiles = world.add<Tilemap>(map);
    tiles.palette = "#";
    tiles.rows = {"....", "#..."};
    const Entity camera = world.create("camera");
    world.add<Transform2D>(camera).position = {-1.5f, 0.0f};
    world.add<Camera2D>(camera);

    CHECK(pick2D(world, {1.1f, 0.1f}, 0.5f) == front);
    CHECK(pick2D(world, {-1.0f, 1.5f}, 0.5f) == back);
    CHECK(pick2D(world, {-1.5f, 0.1f}, 0.5f) == camera);
    CHECK(pick2D(world, {-9.5f, 8.5f}, 0.5f) == map);         // on the tile
    CHECK(pick2D(world, {-9.5f, 9.5f}, 0.5f) == kNullEntity); // an empty cell
    CHECK(pick2D(world, {50.0f, 50.0f}, 0.5f) == kNullEntity);

    const auto rect = bounds2D(world, map, 0.5f);
    REQUIRE(rect.has_value());
    CHECK(rect->y == doctest::Approx(8.0f)); // two rows below the top-left corner
    CHECK(rect->w == doctest::Approx(4.0f));
}

TEST_CASE("3D picking finds the nearest model along the ray") {
    World world;
    const Entity nearBox = world.create("near");
    world.add<Transform3D>(nearBox).position = {0.0f, 0.0f, -5.0f};
    world.add<MeshRenderer>(nearBox);
    const Entity farBox = world.create("far");
    world.add<Transform3D>(farBox).position = {0.0f, 0.0f, -10.0f};
    world.add<MeshRenderer>(farBox);
    const Entity light = world.create("light");
    world.add<Transform3D>(light).position = {3.0f, 0.0f, -5.0f};
    world.add<PointLight>(light);

    const ModelBounds unitCube = [](Entity) -> std::optional<Aabb> {
        return Aabb{{-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f}};
    };
    CHECK(pick3D(world, Ray{{0.0f, 0.0f, 0.0f}, kForward}, unitCube, 0.5f) == nearBox);
    CHECK(pick3D(world, Ray{{3.0f, 0.0f, 0.0f}, kForward}, unitCube, 0.5f) == light);
    CHECK(pick3D(world, Ray{{0.0f, 5.0f, 0.0f}, kForward}, unitCube, 0.5f) == kNullEntity);
    const auto box = bounds3D(world, farBox, unitCube, 0.5f);
    REQUIRE(box.has_value());
    CHECK(box->center().z == doctest::Approx(-10.0f));
}
