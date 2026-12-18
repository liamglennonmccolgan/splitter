// Children in scene files and multi-entity prefabs.
#include <splitter/ecs/Hierarchy.hpp>
#include <splitter/ecs/Reflection.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/render/Components.hpp>
#include <splitter/scene/Scene.hpp>

#include <doctest/doctest.h>

#include <map>

using namespace splitter;

namespace {

struct Files {
    std::map<std::string, std::string, std::less<>> files;
    [[nodiscard]] PrefabReader reader() const {
        return [this](std::string_view path) -> std::optional<std::string> {
            const auto it = files.find(path);
            if (it == files.end()) {
                return std::nullopt;
            }
            return it->second;
        };
    }
};

void registerAll(World& world) {
    registerSceneComponents(world.registry());
    registerRenderComponents(world.registry());
}

Entity childNamed(const World& world, Entity parent, std::string_view name) {
    for (const Entity child : world.childrenOf(parent)) {
        if (world.nameOf(child) == name) {
            return child;
        }
    }
    return kNullEntity;
}

Files cartFiles() {
    Files f;
    f.files["prefabs/cart.json"] = R"({
      "name": "cart",
      "Transform2D": {},
      "Sprite": {"texture": "cart.png"},
      "children": [
        {"name": "wheel", "Transform2D": {"position": {"x": -1.0, "y": -0.5}}, "Sprite": {"texture": "wheel.png"}},
        {"name": "wheel", "Transform2D": {"position": {"x": 1.0, "y": -0.5}}, "Sprite": {"texture": "wheel.png"}},
        {"name": "flag", "Transform2D": {"position": {"x": 0.0, "y": 2.0}}}
      ]
    })";
    return f;
}

std::string loadAndSave(const std::string& text, const Files& files = {}) {
    World world;
    registerAll(world);
    scene::LoadOptions options;
    options.prefabs = files.reader();
    std::string error;
    REQUIRE_MESSAGE(scene::load(world, text, &error, options), error);
    return scene::save(world, files.reader());
}

} // namespace

TEST_CASE("nested children load relative to their parent and save back the same") {
    const std::string text = R"({
  "entities": [
    {
      "name": "house",
      "Transform2D": {"position": {"x": 10.0, "y": 0.0}},
      "children": [
        {
          "name": "roof",
          "Transform2D": {"position": {"x": 0.0, "y": 3.0}},
          "children": [
            {
              "name": "chimney",
              "Transform2D": {"position": {"x": 1.0, "y": 1.0}}
            }
          ]
        },
        {"name": "door", "Transform2D": {"scale": {"x": 0.5, "y": 1.0}}}
      ]
    },
    {"name": "tree", "Transform2D": {"position": {"x": -4.0, "y": 0.0}}}
  ]
}
)";
    World world;
    registerAll(world);
    std::vector<Entity> created;
    scene::LoadOptions options;
    options.created = &created;
    std::string error;
    REQUIRE_MESSAGE(scene::load(world, text, &error, options), error);

    const Entity house = world.findByName("house");
    const Entity roof = world.findByName("roof");
    const Entity chimney = world.findByName("chimney");
    CHECK(world.parentOf(roof) == house);
    CHECK(world.parentOf(chimney) == roof);
    CHECK(world.get<Transform2D>(chimney)->position == Vec2{11.0f, 4.0f});
    CHECK(world.get<LocalTransform2D>(chimney)->position == Vec2{1.0f, 1.0f});
    // Parents before children, in file order.
    REQUIRE(created.size() == 5);
    CHECK(world.nameOf(created[0]) == "house");
    CHECK(world.nameOf(created[1]) == "roof");
    CHECK(world.nameOf(created[2]) == "chimney");
    CHECK(world.nameOf(created[3]) == "door");
    CHECK(world.nameOf(created[4]) == "tree");

    // Moving the parent changes nothing in the children's saved (relative) transforms.
    world.get<Transform2D>(house)->position = {20.0f, 0.0f};
    const std::string saved = scene::save(world);
    CHECK(world.get<Transform2D>(chimney)->position == Vec2{21.0f, 4.0f});
    std::string expected = text;
    expected.replace(expected.find("10.0"), 4, "20.0");
    CHECK(saved == expected);
}

TEST_CASE("local transforms and stray removals are refused in files") {
    World world;
    registerAll(world);
    std::string error;
    CHECK_FALSE(
        scene::load(world, R"({"entities": [{"children": [{"LocalTransform2D": {}}]}]})", &error));
    CHECK(error.find("LocalTransform2D") != std::string::npos);
    CHECK_FALSE(scene::load(world, R"({"entities": [{"removed": true}]})", &error));
    CHECK(error.find("removed") != std::string::npos);
    CHECK_FALSE(scene::load(world, R"({"entities": [{"children": {}}]})", &error));
    CHECK(world.size() == 0);
}

TEST_CASE("a prefab with children makes them for every instance") {
    const Files files = cartFiles();
    World world;
    registerAll(world);
    const Entity cart = scene::instantiate(world, "prefabs/cart.json", files.reader());
    REQUIRE(cart.valid());
    REQUIRE(world.childrenOf(cart).size() == 3);
    const Entity flag = childNamed(world, cart, "flag");
    CHECK(world.get<Transform2D>(flag)->position == Vec2{0.0f, 2.0f});
    CHECK(world.get<Prefab>(flag) == nullptr); // a part of the prefab, not an instance

    // An unchanged instance saves as just its link.
    CHECK(scene::save(world, files.reader()) ==
          "{\"entities\": [{\"Prefab\": {\"path\": \"prefabs/cart.json\"}}]}\n");
}

TEST_CASE("instances change, remove, and add children, and save only that") {
    const Files files = cartFiles();
    // Second wheel recolored (the first is named so the match lines up), the
    // flag removed, a driver added.
    const std::string text = R"({
  "entities": [
    {
      "Prefab": {"path": "prefabs/cart.json"},
      "Transform2D": {"position": {"x": 5.0, "y": 0.0}},
      "children": [
        {"name": "wheel"},
        {"name": "wheel", "Sprite": {"texture": "gold-wheel.png"}},
        {"name": "flag", "removed": true},
        {"name": "driver", "Transform2D": {"position": {"x": 0.0, "y": 1.0}}}
      ]
    }
  ]
}
)";
    World world;
    registerAll(world);
    scene::LoadOptions options;
    options.prefabs = files.reader();
    std::vector<Entity> created;
    options.created = &created;
    std::string error;
    REQUIRE_MESSAGE(scene::load(world, text, &error, options), error);

    const Entity cart = world.entities()[0];
    const auto& children = world.childrenOf(cart);
    REQUIRE(children.size() == 3);
    CHECK(world.get<Sprite>(children[0])->texture == "wheel.png");
    CHECK(world.get<Sprite>(children[1])->texture == "gold-wheel.png");
    CHECK(world.nameOf(children[2]) == "driver");
    CHECK(world.get<Transform2D>(children[2])->position == Vec2{5.0f, 1.0f});
    CHECK(childNamed(world, cart, "flag") == kNullEntity);
    CHECK(created.size() == 4);

    std::vector<Entity> written;
    CHECK(scene::save(world, files.reader(), &written) == text);
    CHECK(written == created); // save games rely on this to match script state
}

TEST_CASE("an unchanged earlier namesake is left out once nothing after it changes") {
    const Files files = cartFiles();
    const std::string text = R"({
  "entities": [
    {
      "Prefab": {"path": "prefabs/cart.json"},
      "children": [
        {"name": "wheel", "Transform2D": {"scale": {"x": 2.0, "y": 2.0}}}
      ]
    }
  ]
}
)";
    CHECK(loadAndSave(text, files) == text);
}

TEST_CASE("children of a nested prefab instance keep their own prefab's parts") {
    Files files = cartFiles();
    files.files["prefabs/train.json"] = R"({
      "name": "train",
      "children": [
        {"name": "front", "Prefab": {"path": "prefabs/cart.json"}},
        {"name": "back", "Prefab": {"path": "prefabs/cart.json"}, "Transform2D": {"position": {"x": -3.0, "y": 0.0}}}
      ]
    })";
    World world;
    registerAll(world);
    const Entity train = scene::instantiate(world, "prefabs/train.json", files.reader());
    REQUIRE(train.valid());
    const Entity back = childNamed(world, train, "back");
    REQUIRE(world.childrenOf(back).size() == 3);
    const Entity flag = childNamed(world, back, "flag");
    CHECK(world.get<Transform2D>(flag)->position == Vec2{-3.0f, 2.0f});

    // Change a part two levels down: the instance writes just the path to it.
    world.add<Sprite>(flag).layer = 7;
    const std::string saved = scene::save(world, files.reader());
    CHECK(saved == R"({
  "entities": [
    {
      "Prefab": {"path": "prefabs/train.json"},
      "children": [
        {
          "name": "back",
          "children": [{"name": "flag", "Sprite": {"layer": 7}}]
        }
      ]
    }
  ]
}
)");
    CHECK(loadAndSave(saved, files) == saved);
}
