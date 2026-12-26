#include <splitter/ecs/Reflection.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/render/Components.hpp>
#include <splitter/scene/Scene.hpp>

#include <doctest/doctest.h>

#include <map>

using namespace splitter;

namespace {

/// Prefab files held in memory.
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

Files coinFiles() {
    Files f;
    f.files["prefabs/coin.json"] = R"({
      "name": "coin",
      "Transform2D": {},
      "Sprite": {"texture": "coin.png", "layer": 3}
    })";
    // A variant: a gold coin is a coin with another texture.
    f.files["prefabs/gold.json"] = R"({
      "Prefab": {"path": "prefabs/coin.json"},
      "Sprite": {"texture": "gold.png"}
    })";
    return f;
}

} // namespace

TEST_CASE("instances get the prefab's components, then their own overrides") {
    const Files files = coinFiles();
    World world;
    registerAll(world);
    scene::LoadOptions options;
    options.prefabs = files.reader();
    std::vector<std::string> used;
    options.prefabsUsed = &used;
    std::string error;
    REQUIRE_MESSAGE(scene::load(world, R"({"entities": [
      {"Prefab": {"path": "prefabs/coin.json"}, "Transform2D": {"position": {"x": 4.0}}},
      {"name": "special", "Prefab": {"path": "prefabs/gold.json"}, "Sprite": {"layer": 9}},
      {"Prefab": {"path": "prefabs/coin.json"}, "Sprite": null}
    ]})",
                                &error, options),
                    error);
    const auto all = world.entities();
    REQUIRE(all.size() == 3);

    CHECK(world.nameOf(all[0]) == "coin");
    CHECK(world.get<Transform2D>(all[0])->position.x == doctest::Approx(4.0f));
    CHECK(world.get<Sprite>(all[0])->texture == "coin.png");
    CHECK(world.get<Prefab>(all[0])->path == "prefabs/coin.json");

    CHECK(world.nameOf(all[1]) == "special");
    CHECK(world.get<Sprite>(all[1])->texture == "gold.png"); // variant
    CHECK(world.get<Sprite>(all[1])->layer == 9);            // instance override
    CHECK(world.get<Prefab>(all[1])->path == "prefabs/gold.json");

    CHECK(world.get<Sprite>(all[2]) == nullptr); // removed by the instance
    CHECK(used.size() == 2);
}

TEST_CASE("saving an instance writes only what differs from its prefab") {
    Files files = coinFiles();
    World world;
    registerAll(world);
    scene::LoadOptions options;
    options.prefabs = files.reader();
    const std::string scene = R"({
  "entities": [
    {
      "Prefab": {"path": "prefabs/coin.json"},
      "Transform2D": {"position": {"x": 4.0, "y": 0.0}}
    },
    {
      "name": "special",
      "Prefab": {"path": "prefabs/gold.json"},
      "Sprite": {"layer": 9}
    },
    {"Prefab": {"path": "prefabs/coin.json"}, "Sprite": null}
  ]
}
)";
    REQUIRE(scene::load(world, scene, nullptr, options));
    CHECK(scene::save(world, files.reader()) == scene);

    // Editing the prefab changes every instance that did not override the field.
    files.files["prefabs/coin.json"] = R"({"name": "coin", "Transform2D": {},
      "Sprite": {"texture": "coin2.png", "layer": 3}})";
    World reloaded;
    registerAll(reloaded);
    REQUIRE(scene::load(reloaded, scene, nullptr, options));
    CHECK(reloaded.get<Sprite>(reloaded.entities()[0])->texture == "coin2.png");

    // Without a reader, instances are saved in full, so nothing is lost.
    const std::string full = scene::save(world);
    CHECK(full.find("coin.png") != std::string::npos);
}

TEST_CASE("prefab errors are reported and leave the world unchanged") {
    Files files = coinFiles();
    files.files["prefabs/loop.json"] = R"({"Prefab": {"path": "prefabs/loop.json"}})";
    files.files["prefabs/typo.json"] = R"({"Sprit": {}})";
    World world;
    registerAll(world);
    scene::LoadOptions options;
    options.prefabs = files.reader();
    std::string error;
    CHECK_FALSE(scene::load(
        world, R"({"entities": [{"Prefab": {"path": "prefabs/missing.json"}}]})", &error, options));
    CHECK(error.find("missing.json") != std::string::npos);
    CHECK_FALSE(scene::load(world, R"({"entities": [{"Prefab": {"path": "prefabs/loop.json"}}]})",
                            &error, options));
    CHECK(error.find("nest") != std::string::npos);
    CHECK_FALSE(scene::load(world, R"({"entities": [{"Prefab": {"path": "prefabs/typo.json"}}]})",
                            &error, options));
    CHECK(error.find("Sprit") != std::string::npos);
    CHECK_FALSE(scene::load(world, R"({"entities": [{"Prefab": {"path": "prefabs/coin.json"}}]})",
                            &error)); // no reader
    CHECK(world.size() == 0);
}

TEST_CASE("copies of a prefab read its files once, until the cache is cleared") {
    Files files = coinFiles();
    int reads = 0;
    const PrefabReader reader = [&](std::string_view path) {
        ++reads;
        return files.reader()(path);
    };
    World world;
    registerAll(world);
    scene::PrefabCache cache;
    for (int i = 0; i < 3; ++i) {
        const Entity gold = scene::instantiate(world, "prefabs/gold.json", reader, nullptr, &cache);
        REQUIRE(gold.valid());
        CHECK(world.get<Sprite>(gold)->texture == "gold.png");
    }
    CHECK(reads == 2); // gold.json, and the coin.json it is a variant of
    cache.clear();
    CHECK(scene::instantiate(world, "prefabs/gold.json", reader, nullptr, &cache).valid());
    CHECK(reads == 4);
    CHECK_FALSE(scene::instantiate(world, "nope.json", reader, nullptr, &cache).valid());
}

TEST_CASE("instantiate creates one entity from a prefab") {
    const Files files = coinFiles();
    World world;
    registerAll(world);
    const Entity gold = scene::instantiate(world, "prefabs/gold.json", files.reader());
    REQUIRE(gold.valid());
    CHECK(world.nameOf(gold) == "coin");
    CHECK(world.get<Sprite>(gold)->texture == "gold.png");
    CHECK(world.get<Prefab>(gold)->path == "prefabs/gold.json");
    std::string error;
    CHECK_FALSE(scene::instantiate(world, "nope.json", files.reader(), &error).valid());
    CHECK(world.size() == 1);
}
