// Rows of prefab instances along a spline: placing them, following the path,
// and keeping what people and scripts did to single copies.
#include <splitter/ecs/Hierarchy.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/render/Components.hpp>
#include <splitter/scene/Scene.hpp>
#include <splitter/scene/SplineCopies.hpp>
#include <splitter/spline/Spline.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <map>
#include <string>

using namespace splitter;

namespace {

struct Fixture {
    World world;
    std::map<std::string, std::string> files{
        {"post.json", R"({"name": "post", "Transform3D": {"position": {"x": 0, "y": 0.5, "z": 0},
                          "scale": {"x": 0.2, "y": 1, "z": 0.2}}, "Sprite": {"layer": 1},
                          "children": [{"name": "cap", "Transform3D": {}}]})"},
        {"coin.json", R"({"name": "coin", "Transform2D": {}, "Sprite": {"layer": 5}})"},
        {"fence.json",
         R"({"name": "fence", "Transform3D": {},
             "Spline": {"points": [{"x": 0, "y": 0, "z": 0}, {"x": 0, "y": 0, "z": -10}]},
             "children": [{"name": "posts", "Transform3D": {},
                           "SplineCopies": {"prefab": "post.json", "spacing": 2.0}}]})"},
        {"endless.json", R"({"name": "endless", "Transform3D": {},
             "Spline": {"points": [{"x": 0, "y": 0, "z": 0}, {"x": 0, "y": 0, "z": -4}]},
             "SplineCopies": {"prefab": "endless.json"}})"},
    };
    PrefabReader reader = [this](std::string_view path) -> std::optional<std::string> {
        const auto it = files.find(std::string(path));
        return it == files.end() ? std::nullopt : std::optional(it->second);
    };
    Fixture() { setUp(world); }
    static void setUp(World& w) {
        registerRenderComponents(w.registry());
        registerSplineComponents(w.registry());
        registerSceneComponents(w.registry());
    }
    void load(World& w, const std::string& json) const {
        std::string error;
        scene::LoadOptions options;
        options.prefabs = reader;
        REQUIRE_MESSAGE(scene::load(w, json, &error, options), error);
    }
    std::string save() { return scene::save(world, reader); }
    void sync() {
        updateTransforms(world);
        syncSplineCopies(world, reader);
    }
    static Entity copy(World& w, Entity owner, int index) {
        for (const Entity e : w.childrenOf(owner)) {
            if (const auto* c = w.get<SplineCopy>(e); c != nullptr && c->index == index) {
                return e;
            }
        }
        return kNullEntity;
    }
    Entity copy(int index) { return copy(world, world.findByName("posts"), index); }
};

constexpr const char* kFence = R"({"entities": [
    {"Prefab": {"path": "fence.json"}, "Transform3D": {"position": {"x": 5, "y": 0, "z": 0}}}]})";

} // namespace

TEST_CASE("copies are separate prefab instances, spaced evenly along the path") {
    Fixture f;
    f.load(f.world, kFence);
    const Entity posts = f.world.findByName("posts");
    REQUIRE(f.world.childrenOf(posts).size() == 6); // both ends of 10 m, every 2 m
    for (int i = 1; i <= 6; ++i) {
        const Entity post = f.copy(i);
        REQUIRE(post.valid());
        CHECK(f.world.nameOf(post) == "post");
        CHECK(f.world.get<Sprite>(post)->layer == 1);
        CHECK(f.world.childrenOf(post).size() == 1);
        const auto& t = *f.world.get<Transform3D>(post);
        CHECK(length(t.position - Vec3{5.0f, 0.5f, -2.0f * static_cast<float>(i - 1)}) < 1e-4f);
        CHECK(t.scale.x == doctest::Approx(0.2f)); // the prefab's own
    }
    // A longer path gets more, a shorter one fewer, and the rest slide along.
    const Entity kept = f.copy(2);
    auto& points = f.world.get<Spline>(f.world.findByName("fence"))->points;
    points[1] = {0, 0, -21};
    f.sync();
    CHECK(f.world.childrenOf(posts).size() == 12);
    CHECK(f.copy(2) == kept); // the same entity, not a new one
    CHECK(f.world.get<Transform3D>(kept)->position.z == doctest::Approx(-21.0f / 11.0f));
    points[1] = {0, 0, -4};
    f.sync();
    CHECK(f.world.childrenOf(posts).size() == 3);
    // Back to where it started, there is nothing to save.
    points[1] = {0, 0, -10};
    f.sync();
    World again;
    Fixture::setUp(again);
    f.load(again, kFence);
    CHECK(f.save() == scene::save(again, f.reader));
    CHECK(f.save().find("SplineCopy") == std::string::npos);
}

TEST_CASE("changed, moved, and removed copies are kept, and saved one by one") {
    Fixture f;
    f.load(f.world, kFence);
    f.world.get<Sprite>(f.copy(3))->layer = 9;
    f.world.get<Transform3D>(f.copy(5))->position.x += 1.0f;
    f.world.destroy(f.copy(2));
    f.sync();
    CHECK(f.world.get<SplineCopies>(f.world.findByName("posts"))->removed ==
          std::vector<float>{2.0f});

    const std::string saved = f.save();
    World again;
    Fixture::setUp(again);
    f.load(again, saved);
    CHECK(scene::save(again, f.reader) == saved);
    for (World* w : {&f.world, &again}) {
        const Entity posts = w->findByName("posts");
        CHECK(w->childrenOf(posts).size() == 5);
        CHECK_FALSE(Fixture::copy(*w, posts, 2).valid());
        CHECK(w->get<Sprite>(Fixture::copy(*w, posts, 3))->layer == 9);
        CHECK(w->get<Transform3D>(Fixture::copy(*w, posts, 5))->position.x ==
              doctest::Approx(6.0f));
        // The changed one still follows the path; the moved one stays put.
        w->get<Spline>(w->findByName("fence"))->points[1] = {0, 0, -10.5f};
        updateTransforms(*w);
        syncSplineCopies(*w, f.reader);
        CHECK(w->get<Transform3D>(Fixture::copy(*w, posts, 3))->position.z ==
              doctest::Approx(-4.2f));
        CHECK(w->get<Transform3D>(Fixture::copy(*w, posts, 5))->position.z ==
              doctest::Approx(-8.0f));
    }
    // Both can be taken back.
    const Entity posts = f.world.findByName("posts");
    f.world.get<SplineCopies>(posts)->removed.clear();
    f.world.get<SplineCopy>(f.copy(5))->moved = false;
    f.sync();
    CHECK(f.copy(2).valid());
    CHECK(f.world.get<Transform3D>(f.copy(5))->position.x == doctest::Approx(5.0f));
    f.sync();
    CHECK_FALSE(f.world.get<SplineCopy>(f.copy(5))->moved);
}

TEST_CASE("saving lists copies in the order loading makes them") {
    Fixture f;
    f.load(f.world, kFence);
    const Entity posts = f.world.findByName("posts");
    f.world.get<Sprite>(f.copy(4))->layer = 9;
    const Entity extra = f.world.create("sign");
    f.world.add<Transform3D>(extra);
    f.world.setParent(extra, posts);
    std::vector<Entity> written;
    const std::string saved = scene::save(f.world, f.reader, &written);
    World again;
    Fixture::setUp(again);
    std::vector<Entity> created;
    scene::LoadOptions options;
    options.prefabs = f.reader;
    options.created = &created;
    REQUIRE(scene::load(again, saved, nullptr, options));
    REQUIRE(created.size() == written.size());
    for (std::size_t i = 0; i < created.size(); ++i) {
        CHECK(again.nameOf(created[i]) == f.world.nameOf(written[i]));
        const auto* a = again.get<SplineCopy>(created[i]);
        const auto* b = f.world.get<SplineCopy>(written[i]);
        REQUIRE((a == nullptr) == (b == nullptr));
        CHECK((a == nullptr || a->index == b->index));
    }
}

TEST_CASE("copies work in 2D, and can keep their own rotation") {
    Fixture f;
    f.load(f.world, R"({"entities": [{"name": "arc", "Transform2D": {},
        "Spline": {"mode": "corner", "points": [{"x": 0, "y": 0, "z": 0}, {"x": 0, "y": 6, "z": 0}]},
        "SplineCopies": {"prefab": "coin.json", "spacing": 3.0, "offset": {"x": 0, "y": 1, "z": 0}}}]})");
    const Entity arc = f.world.findByName("arc");
    REQUIRE(f.world.childrenOf(arc).size() == 3);
    const auto* t = f.world.get<Transform2D>(Fixture::copy(f.world, arc, 2));
    REQUIRE(t != nullptr);
    CHECK(t->position.x == doctest::Approx(-1.0f)); // left of a path going up
    CHECK(t->position.y == doctest::Approx(3.0f));
    CHECK(t->rotation == doctest::Approx(kPi / 2.0f));
    f.world.get<SplineCopies>(arc)->orient = false;
    f.sync();
    CHECK(f.world.get<Transform2D>(Fixture::copy(f.world, arc, 2))->rotation ==
          doctest::Approx(0.0f));
}

TEST_CASE("a new prefab replaces the copies, and letting go keeps them") {
    Fixture f;
    f.load(f.world, kFence);
    const Entity posts = f.world.findByName("posts");
    f.files["rail.json"] = R"({"name": "rail", "Transform3D": {}})";
    f.world.get<SplineCopies>(posts)->prefab = "rail.json";
    f.sync();
    REQUIRE(f.world.childrenOf(posts).size() == 6);
    CHECK(f.world.nameOf(f.copy(1)) == "rail");
    // A missing prefab, and one that contains itself, make none and do not hang.
    f.world.get<SplineCopies>(posts)->prefab = "nothing.json";
    f.sync();
    CHECK(f.world.childrenOf(posts).empty());
    f.world.get<SplineCopies>(posts)->prefab = "endless.json";
    f.sync();
    CHECK(f.world.childrenOf(posts).size() == 6);
    f.world.get<SplineCopies>(posts)->prefab = "post.json";
    f.sync();
    f.world.remove<SplineCopies>(posts);
    f.sync();
    CHECK(f.world.childrenOf(posts).size() == 6);
    World again;
    Fixture::setUp(again);
    f.load(again, f.save());
    CHECK(again.childrenOf(again.findByName("posts")).size() == 6);
}
