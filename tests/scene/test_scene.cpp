#include <splitter/ecs/Reflection.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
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
