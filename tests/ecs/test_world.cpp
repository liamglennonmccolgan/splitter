#include <splitter/ecs/Reflection.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>

#include <doctest/doctest.h>

using namespace splitter;

namespace {
struct Health {
    int hp = 10;
};
struct Tag {};
} // namespace

TEST_CASE("entities are recycled with a new generation") {
    World world;
    const Entity a = world.create();
    world.destroy(a);
    CHECK_FALSE(world.alive(a));
    const Entity b = world.create();
    CHECK(b.index == a.index);
    CHECK(b.generation != a.generation);
    CHECK(world.alive(b));
    CHECK(Entity::fromBits(b.toBits()) == b);
}

TEST_CASE("components are added, read, and removed") {
    World world;
    const Entity e = world.create("hero");
    world.add<Health>(e, {25});
    REQUIRE(world.get<Health>(e) != nullptr);
    CHECK(world.get<Health>(e)->hp == 25);
    CHECK(world.has<Name>(e));
    CHECK(world.nameOf(e) == "hero");
    CHECK(world.findByName("hero") == e);

    world.remove<Health>(e);
    CHECK_FALSE(world.has<Health>(e));
    world.destroy(e);
    CHECK(world.get<Name>(e) == nullptr);
    CHECK_FALSE(world.findByName("hero").valid());
}

TEST_CASE("each visits only entities with every listed component") {
    World world;
    for (int i = 0; i < 10; ++i) {
        const Entity e = world.create();
        world.add<Health>(e, {i});
        if (i % 2 == 0) {
            world.add<Tag>(e);
        }
    }
    int visited = 0;
    int total = 0;
    world.each<Tag, Health>([&](Entity, Tag&, Health& h) {
        ++visited;
        total += h.hp;
    });
    CHECK(visited == 5);
    CHECK(total == 0 + 2 + 4 + 6 + 8);

    // query() returns a snapshot that is safe to destroy from.
    for (const Entity e : world.query<Tag>()) {
        world.destroy(e);
    }
    CHECK(world.count<Tag>() == 0);
    CHECK(world.count<Health>() == 5);
}

TEST_CASE("clear restarts slot order so reloaded scenes match") {
    World world;
    const Entity first = world.create("a");
    world.create("b");
    world.clear();
    CHECK(world.size() == 0);
    CHECK_FALSE(world.alive(first));
    const Entity again = world.create("c");
    CHECK(again.index == 0);
    CHECK(world.entities().size() == 1);
}

TEST_CASE("the registry reaches component fields by name") {
    World world;
    const ComponentInfo* info = world.registry().find("Transform2D");
    REQUIRE(info != nullptr);
    const FieldInfo* position = info->field("position");
    REQUIRE(position != nullptr);
    CHECK(position->type == FieldType::Vec2);
    CHECK(info->field("rotation")->type == FieldType::Angle);

    const Entity e = world.create();
    void* t = info->getOrAdd(world, e);
    position->get<Vec2>(t) = {3.0f, 4.0f};
    CHECK(world.get<Transform2D>(e)->position == Vec2{3.0f, 4.0f});
    info->remove(world, e);
    CHECK_FALSE(world.has<Transform2D>(e));
}
