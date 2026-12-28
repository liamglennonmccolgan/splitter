#include <splitter/ecs/Reflection.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/ndim/Components.hpp>
#include <splitter/render/Components.hpp>
#include <splitter/scene/Scene.hpp>

#include <doctest/doctest.h>

using namespace splitter;

namespace {
void registerAll(World& world) {
    registerRenderComponents(world.registry());
}

constexpr const char* kScene = R"({
  "entities": [
    {
      "name": "hero",
      "Transform2D": {"position": {"x": 1.5, "y": 2.0}, "rotation": 90.0},
      "Sprite": {
        "texture": "hero.png",
        "color": {"r": 1.0, "g": 0.5, "b": 0.25, "a": 1.0}
      }
    },
    {"name": "level", "Tilemap": {"palette": "#", "rows": ["..", "##"]}},
    {"Transform2D": {}}
  ]
}
)";
} // namespace

TEST_CASE("scenes load components, with angles in degrees") {
    World world;
    registerAll(world);
    std::string error;
    REQUIRE(scene::load(world, kScene, &error));
    CHECK(world.size() == 3);

    const Entity hero = world.findByName("hero");
    const auto* t = world.get<Transform2D>(hero);
    REQUIRE(t != nullptr);
    CHECK(t->position == Vec2{1.5f, 2.0f});
    CHECK(t->rotation == doctest::Approx(kPi / 2));
    CHECK(t->scale == Vec2{1.0f, 1.0f}); // default kept
    CHECK(world.get<Sprite>(hero)->color.g == 0.5f);
    CHECK(world.get<Tilemap>(world.findByName("level"))->rows.size() == 2);
}

TEST_CASE("saving a loaded scene reproduces it byte for byte") {
    World world;
    registerAll(world);
    REQUIRE(scene::load(world, kScene));
    CHECK(scene::save(world) == kScene);
}

TEST_CASE("bad scenes are rejected without touching the world") {
    World world;
    registerAll(world);
    world.create("existing");
    std::string error;

    CHECK_FALSE(scene::load(world, R"({"entities": [{"Spirte": {}}]})", &error));
    CHECK(error.find("Spirte") != std::string::npos);
    CHECK_FALSE(scene::load(world, R"({"entities": [{"Sprite": {"colour": {}}}]})", &error));
    CHECK(error.find("colour") != std::string::npos);
    CHECK_FALSE(scene::load(world, R"({"entities": [{"name": "a"}, {"Sprite": {"layer": "top"}}]})",
                            &error));
    CHECK(error.find("layer") != std::string::npos);
    CHECK_FALSE(scene::load(world, "{ nope", &error));

    CHECK(world.size() == 1);
}

TEST_CASE("a half turn is saved the same way every time") {
    World world;
    std::string text = R"({"entities": [{"Transform3D": {"rotation": {"x": 0, "y": -180, "z": 0}}},
                                        {"Transform3D": {"rotation": {"x": 0, "y": 180, "z": 0}}}]})";
    for (int i = 0; i < 3; ++i) {
        REQUIRE(scene::load(world, text));
        text = scene::save(world);
        CHECK(text.find("-180") == std::string::npos);
        CHECK(text.find("180.0") != std::string::npos);
    }
}

TEST_CASE("3D transforms save rotations as Euler degrees and round-trip byte for byte") {
    constexpr const char* scene3d = R"({
  "entities": [
    {
      "name": "camera",
      "Transform3D": {
        "position": {"x": 0.0, "y": 12.5, "z": -3.0},
        "rotation": {"x": -35.264, "y": 45.0, "z": 0.0}
      }
    },
    {"Transform3D": {"rotation": {"x": 0.0, "y": -90.0, "z": 10.0}, "scale": {"x": 2.0, "y": 2.0, "z": 2.0}}}
  ]
}
)";
    World world;
    REQUIRE(scene::load(world, scene3d));
    const auto* t = world.get<Transform3D>(world.findByName("camera"));
    REQUIRE(t != nullptr);
    // Yaw 45 then pitch down: looking toward -X -Z and below the horizon.
    CHECK(t->forward().x < 0.0f);
    CHECK(t->forward().z < 0.0f);
    CHECK(t->forward().y < 0.0f);

    const std::string saved = scene::save(world);
    World again;
    REQUIRE(scene::load(again, saved));
    CHECK(scene::save(again) == saved);
    CHECK(saved.find("\"y\": -90.0") != std::string::npos);
    CHECK(saved.find("-35.264") != std::string::npos);
}

TEST_CASE("float lists and angle lists round-trip, angles in degrees") {
    constexpr const char* scene = R"({
  "entities": [
    {
      "name": "emblem",
      "HyperShape": {
        "shape": "24-cell",
        "angles": [0.0, 0.0, 45.0],
        "spin": [10.0],
        "offset": [0.0, 0.0, 0.0, 0.5]
      }
    }
  ]
}
)";
    World world;
    registerNdimComponents(world.registry());
    REQUIRE(scene::load(world, scene));
    const auto* shape = world.get<HyperShape>(world.findByName("emblem"));
    REQUIRE(shape != nullptr);
    REQUIRE(shape->angles.size() == 3);
    CHECK(shape->angles[2] == doctest::Approx(degreesToRadians(45.0f)));
    CHECK(shape->offset == std::vector<float>{0.0f, 0.0f, 0.0f, 0.5f});
    CHECK(scene::save(world) == scene);
    std::string error;
    CHECK_FALSE(
        scene::load(world, R"({"entities": [{"HyperShape": {"angles": [1, "x"]}}]})", &error));
}
