// Parent/child links and transform propagation.
#include <splitter/ecs/Hierarchy.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>

#include <doctest/doctest.h>

using namespace splitter;

namespace {

void checkNear(Vec3 a, Vec3 b) {
    CHECK(a.x == doctest::Approx(b.x).epsilon(1e-4));
    CHECK(a.y == doctest::Approx(b.y).epsilon(1e-4));
    CHECK(a.z == doctest::Approx(b.z).epsilon(1e-4));
}

void checkNear(Vec2 a, Vec2 b) {
    CHECK(a.x == doctest::Approx(b.x).epsilon(1e-4));
    CHECK(a.y == doctest::Approx(b.y).epsilon(1e-4));
}

Entity at3D(World& world, const char* name, Vec3 position) {
    const Entity e = world.create(name);
    world.add<Transform3D>(e).position = position;
    return e;
}

} // namespace

TEST_CASE("setParent links entities in order and refuses loops") {
    World world;
    const Entity house = world.create("house");
    const Entity walls = world.create("walls");
    const Entity roof = world.create("roof");
    const Entity chimney = world.create("chimney");

    CHECK(world.setParent(walls, house));
    CHECK(world.setParent(roof, house));
    CHECK(world.setParent(chimney, roof));
    CHECK(world.parentOf(roof) == house);
    CHECK_FALSE(world.parentOf(house).valid());
    CHECK(world.childrenOf(house) == std::vector<Entity>{walls, roof});
    CHECK(world.isDescendant(chimney, house));
    CHECK_FALSE(world.isDescendant(house, chimney));

    // No entity may end up inside itself.
    CHECK_FALSE(world.setParent(house, chimney));
    CHECK_FALSE(world.setParent(house, house));
    CHECK(world.parentOf(house) == kNullEntity);

    // Setting the same parent keeps the child's place; a new parent appends.
    CHECK(world.setParent(walls, house));
    CHECK(world.childrenOf(house) == std::vector<Entity>{walls, roof});
    CHECK(world.setParent(chimney, house));
    CHECK(world.childrenOf(roof).empty());
    CHECK(world.childrenOf(house) == std::vector<Entity>{walls, roof, chimney});

    CHECK(world.setParent(walls, kNullEntity));
    CHECK_FALSE(world.parentOf(walls).valid());
    CHECK(world.childrenOf(house) == std::vector<Entity>{roof, chimney});
}

TEST_CASE("destroying a parent destroys its children") {
    World world;
    const Entity house = world.create("house");
    const Entity roof = world.create("roof");
    const Entity chimney = world.create("chimney");
    const Entity tree = world.create("tree");
    world.setParent(roof, house);
    world.setParent(chimney, roof);
    world.setParent(tree, house);

    world.destroy(roof);
    CHECK_FALSE(world.alive(roof));
    CHECK_FALSE(world.alive(chimney));
    CHECK(world.childrenOf(house) == std::vector<Entity>{tree});

    world.destroy(house);
    CHECK_FALSE(world.alive(tree));
    CHECK(world.size() == 0);
}

TEST_CASE("3D children follow their parent and keep their own moves") {
    World world;
    const Entity cart = at3D(world, "cart", {10.0f, 0.0f, 0.0f});
    world.get<Transform3D>(cart)->rotation = Quat::axisAngle(kUp, kPi / 2.0f);
    world.get<Transform3D>(cart)->scale = {2.0f, 2.0f, 2.0f};
    const Entity wheel = at3D(world, "wheel", {1.0f, 0.0f, 0.0f});

    // Not keeping the world transform: the wheel's transform is relative.
    REQUIRE(world.setParent(wheel, cart, false));
    REQUIRE(world.has<LocalTransform3D>(wheel));
    updateTransforms(world);
    // A quarter turn around +Y sends +X to -Z; the parent's scale doubles the offset.
    checkNear(world.get<Transform3D>(wheel)->position, {10.0f, 0.0f, -2.0f});
    checkNear(world.get<Transform3D>(wheel)->scale, {2.0f, 2.0f, 2.0f});

    // The parent moves: the wheel follows.
    world.get<Transform3D>(cart)->position = {0.0f, 5.0f, 0.0f};
    updateTransforms(world);
    checkNear(world.get<Transform3D>(wheel)->position, {0.0f, 5.0f, -2.0f});

    // Something moves the wheel itself: it stays there, relative to the cart from now on.
    world.get<Transform3D>(wheel)->position = {0.0f, 5.0f, -4.0f};
    updateTransforms(world);
    checkNear(world.get<Transform3D>(wheel)->position, {0.0f, 5.0f, -4.0f});
    checkNear(world.get<LocalTransform3D>(wheel)->position, {2.0f, 0.0f, 0.0f});
    world.get<Transform3D>(cart)->position = {1.0f, 5.0f, 0.0f};
    updateTransforms(world);
    checkNear(world.get<Transform3D>(wheel)->position, {1.0f, 5.0f, -4.0f});

    // Editing the local transform moves the wheel relative to the cart.
    world.get<LocalTransform3D>(wheel)->position = {0.0f, 1.0f, 0.0f};
    updateTransforms(world);
    checkNear(world.get<Transform3D>(wheel)->position, {1.0f, 7.0f, 0.0f});

    // Detached, it keeps its world transform and loses the local one.
    CHECK(world.setParent(wheel, kNullEntity));
    CHECK_FALSE(world.has<LocalTransform3D>(wheel));
    checkNear(world.get<Transform3D>(wheel)->position, {1.0f, 7.0f, 0.0f});
}

TEST_CASE("keeping the world transform leaves a reparented child in place") {
    World world;
    const Entity a = at3D(world, "a", {3.0f, 0.0f, 0.0f});
    world.get<Transform3D>(a)->rotation = Quat::axisAngle(kUp, 0.7f);
    const Entity b = at3D(world, "b", {-2.0f, 1.0f, 4.0f});
    world.get<Transform3D>(b)->rotation = Quat::axisAngle(kRight, 0.3f);
    const Transform3D before = *world.get<Transform3D>(b);

    REQUIRE(world.setParent(b, a));
    updateTransforms(world);
    checkNear(world.get<Transform3D>(b)->position, before.position);
    checkNear(world.get<Transform3D>(b)->forward(), before.forward());
}

TEST_CASE("2D children rotate and scale with their parent, through grandchildren") {
    World world;
    const Entity arm = world.create("arm");
    world.add<Transform2D>(arm, Transform2D{{5.0f, 5.0f}, kPi / 2.0f, {2.0f, 1.0f}});
    const Entity hand = world.create("hand");
    world.add<Transform2D>(hand, Transform2D{{1.0f, 0.0f}, 0.0f, {1.0f, 1.0f}});
    const Entity finger = world.create("finger");
    world.add<Transform2D>(finger, Transform2D{{0.0f, 1.0f}, 0.0f, {1.0f, 1.0f}});
    REQUIRE(world.setParent(hand, arm, false));
    REQUIRE(world.setParent(finger, hand, false));
    updateTransforms(world);

    // The arm's x scale doubles the hand's offset, then the quarter turn points it up.
    checkNear(world.get<Transform2D>(hand)->position, {5.0f, 7.0f});
    CHECK(world.get<Transform2D>(hand)->rotation == doctest::Approx(kPi / 2.0f));
    // The finger's +Y offset, scaled by y 1 and turned a quarter, points left.
    checkNear(world.get<Transform2D>(finger)->position, {4.0f, 7.0f});

    world.get<Transform2D>(arm)->rotation = 0.0f;
    updateTransforms(world);
    checkNear(world.get<Transform2D>(hand)->position, {7.0f, 5.0f});
    checkNear(world.get<Transform2D>(finger)->position, {7.0f, 6.0f});
}

TEST_CASE("an entity with no transform groups its children without moving them") {
    World world;
    const Entity group = world.create("group");
    const Entity box = at3D(world, "box", {1.0f, 2.0f, 3.0f});
    REQUIRE(world.setParent(box, group, false));
    updateTransforms(world);
    checkNear(world.get<Transform3D>(box)->position, {1.0f, 2.0f, 3.0f});
    checkNear(worldTransform3D(world, group).position, {});
}
