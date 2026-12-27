#include <splitter/camera/CameraRigs.hpp>
#include <splitter/ecs/Reflection.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/platform/Input.hpp>
#include <splitter/render/Components3D.hpp>

#include <doctest/doctest.h>

#include <cmath>

using namespace splitter;

namespace {
ActionMap actions(std::initializer_list<std::pair<const char*, const char*>> list) {
    ActionMap map;
    for (const auto& [name, binding] : list) {
        map.actions[name].push_back(*InputBinding::parse(binding));
    }
    return map;
}
} // namespace

TEST_CASE("first-person look turns with the mouse and clamps pitch, flying moves") {
    World world;
    Input input;
    input.setActionMap(actions({{"moveForward", "Key:W"}}));
    const Entity cam = world.create();
    world.add<Transform3D>(cam);
    FirstPersonCamera rig;
    rig.flySpeed = 4.0f;
    world.add<FirstPersonCamera>(cam, rig);

    input.addMouseMotion({-200.0f, 0.0f}); // move left: turn left
    updateCameraRigs(world, input, {}, 1.0f / 60.0f);
    input.endStep();
    CHECK(world.get<FirstPersonCamera>(cam)->yaw == doctest::Approx(0.5f));
    CHECK(world.get<Transform3D>(cam)->forward().x < 0.0f);

    input.addMouseMotion({0.0f, -100000.0f}); // far up: stops at the limit
    updateCameraRigs(world, input, {}, 1.0f / 60.0f);
    input.endStep();
    CHECK(world.get<FirstPersonCamera>(cam)->pitch == doctest::Approx(rig.pitchLimit));

    world.get<FirstPersonCamera>(cam)->pitch = 0.0f;
    world.get<FirstPersonCamera>(cam)->yaw = 0.0f;
    input.setKey(Key::W, true);
    updateCameraRigs(world, input, {}, 0.5f);
    CHECK(world.get<Transform3D>(cam)->position.z == doctest::Approx(-2.0f));
}

TEST_CASE("orbit cameras follow their target at a fixed angle and zoom with the wheel") {
    World world;
    registerCameraComponents(world.registry());
    Input input;
    const Entity hero = world.create("hero");
    Transform3D heroAt;
    heroAt.position = {5.0f, 0.0f, 5.0f};
    world.add<Transform3D>(hero, heroAt);

    const Entity cam = world.create();
    world.add<Transform3D>(cam);
    world.add<Camera3D>(cam, Camera3D{.orthographic = true});
    OrbitCamera rig;
    rig.target = "hero";
    rig.followSharpness = 0.0f; // snap
    rig.distance = 20.0f;
    world.add<OrbitCamera>(cam, rig);

    updateCameraRigs(world, input, {}, 1.0f / 60.0f);
    const auto& t = *world.get<Transform3D>(cam);
    CHECK(distance(t.position, heroAt.position) == doctest::Approx(20.0f));
    // Looking at the hero, from above.
    CHECK(dot(t.forward(), normalize(heroAt.position - t.position)) == doctest::Approx(1.0f));
    CHECK(t.position.y > 0.0f);
    CHECK(world.get<Camera3D>(cam)->viewHeight == doctest::Approx(20.0f));

    input.addWheel(2.0f); // zoom in two steps
    updateCameraRigs(world, input, {}, 1.0f / 60.0f);
    CHECK(world.get<OrbitCamera>(cam)->distance == doctest::Approx(20.0f * 0.81f));
}

TEST_CASE("RTS cameras pan with keys and screen edges, within bounds") {
    World world;
    Input input;
    input.setActionMap(actions({{"panRight", "Key:D"}}));
    const Entity cam = world.create();
    world.add<Transform3D>(cam);
    RtsCamera rig;
    rig.bounds = {-10.0f, -10.0f, 20.0f, 20.0f};
    world.add<RtsCamera>(cam, rig);

    input.setKey(Key::D, true);
    updateCameraRigs(world, input, {}, 0.2f);
    CHECK(world.get<RtsCamera>(cam)->focus.x == doctest::Approx(5.0f)); // 25 m/s * 0.2 s
    updateCameraRigs(world, input, {}, 1.0f);
    CHECK(world.get<RtsCamera>(cam)->focus.x == doctest::Approx(10.0f)); // clamped
    input.setKey(Key::D, false);

    // The mouse at the top edge pans forward (-Z), but only while it is over the window.
    input.setMousePosition({640.0f, 2.0f});
    CameraRigContext ctx;
    updateCameraRigs(world, input, ctx, 0.1f);
    CHECK(world.get<RtsCamera>(cam)->focus.z == doctest::Approx(0.0f));
    ctx.pointerInside = true;
    updateCameraRigs(world, input, ctx, 0.1f);
    CHECK(world.get<RtsCamera>(cam)->focus.z < -2.0f);
}

TEST_CASE("two fingers drag the ground with them and turn the view") {
    World world;
    Input input;
    const Entity cam = world.create();
    world.add<Transform3D>(cam);
    world.add<Camera3D>(cam);
    RtsCamera rig;
    rig.bounds = {};
    world.add<RtsCamera>(cam, rig);
    CameraRigContext ctx;
    ctx.viewport = {1280.0f, 720.0f};
    updateCameraRigs(world, input, ctx, 1.0f / 60.0f);

    // Where the ground under the middle of the screen appears once the camera has moved.
    const Vec3 ground = world.get<RtsCamera>(cam)->focus;
    const auto onScreen = [&] {
        const Mat4 view = viewMatrix(*world.get<Transform3D>(cam));
        const Mat4 projection = projectionMatrix(*world.get<Camera3D>(cam), 1280.0f / 720.0f);
        return *worldToScreen(projection * view, ground, ctx.viewport);
    };
    CHECK(onScreen().x == doctest::Approx(640.0f).epsilon(0.01));
    input.addPan({60.0f, 40.0f});
    updateCameraRigs(world, input, ctx, 1.0f / 60.0f);
    input.endStep();
    CHECK(onScreen().x == doctest::Approx(700.0f).epsilon(0.02));
    CHECK(onScreen().y == doctest::Approx(400.0f).epsilon(0.02));

    // Fingers turning counter-clockwise turn what is right of the middle toward the top.
    const float yaw = world.get<RtsCamera>(cam)->yaw;
    input.addTwist(0.3f);
    updateCameraRigs(world, input, ctx, 1.0f / 60.0f);
    CHECK(world.get<RtsCamera>(cam)->yaw == doctest::Approx(yaw - 0.3f));
    const Vec3 side = world.get<RtsCamera>(cam)->focus + Vec3{std::cos(yaw), 0, -std::sin(yaw)} * 5;
    const Mat4 view = viewMatrix(*world.get<Transform3D>(cam));
    const Mat4 projection = projectionMatrix(*world.get<Camera3D>(cam), 1280.0f / 720.0f);
    CHECK(worldToScreen(projection * view, side, ctx.viewport)->y < 355.0f);
}
