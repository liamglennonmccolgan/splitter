#include "splitter/ecs/Hierarchy.hpp"

#include "splitter/ecs/World.hpp"

#include <cmath>
#include <vector>

namespace splitter {

namespace {

/// The world transform a child had after its last update, to tell whether
/// something else moved it since. Internal: not registered, never saved.
struct TransformSync {
    Transform2D last2D;
    Transform3D last3D;
    bool synced = false;
};

float safeDivide(float a, float b) {
    return b == 0.0f ? 0.0f : a / b;
}

Vec3 multiply(Vec3 a, Vec3 b) {
    return {a.x * b.x, a.y * b.y, a.z * b.z};
}

Vec3 divide(Vec3 a, Vec3 b) {
    return {safeDivide(a.x, b.x), safeDivide(a.y, b.y), safeDivide(a.z, b.z)};
}

Vec2 rotate2D(float radians, Vec2 v) {
    const float c = std::cos(radians);
    const float s = std::sin(radians);
    return {c * v.x - s * v.y, s * v.x + c * v.y};
}

Transform3D compose(const Transform3D& parent, const LocalTransform3D& local) {
    Transform3D world;
    world.position =
        parent.position + rotate(parent.rotation, multiply(parent.scale, local.position));
    world.rotation = normalize(parent.rotation * local.rotation);
    world.scale = multiply(parent.scale, local.scale);
    return world;
}

LocalTransform3D relative(const Transform3D& parent, const Transform3D& world) {
    const Quat inverse = conjugate(normalize(parent.rotation));
    LocalTransform3D local;
    local.position = divide(rotate(inverse, world.position - parent.position), parent.scale);
    local.rotation = normalize(inverse * world.rotation);
    local.scale = divide(world.scale, parent.scale);
    return local;
}

Transform2D compose(const Transform2D& parent, const LocalTransform2D& local) {
    Transform2D world;
    const Vec2 scaled{parent.scale.x * local.position.x, parent.scale.y * local.position.y};
    world.position = parent.position + rotate2D(parent.rotation, scaled);
    world.rotation = parent.rotation + local.rotation;
    world.scale = {parent.scale.x * local.scale.x, parent.scale.y * local.scale.y};
    return world;
}

LocalTransform2D relative(const Transform2D& parent, const Transform2D& world) {
    const Vec2 unrotated = rotate2D(-parent.rotation, world.position - parent.position);
    LocalTransform2D local;
    local.position = {safeDivide(unrotated.x, parent.scale.x),
                      safeDivide(unrotated.y, parent.scale.y)};
    local.rotation = world.rotation - parent.rotation;
    local.scale = {safeDivide(world.scale.x, parent.scale.x),
                   safeDivide(world.scale.y, parent.scale.y)};
    return local;
}

Transform3D to3D(const Transform2D& t) {
    Transform3D out;
    out.position = {t.position.x, t.position.y, 0.0f};
    out.rotation = Quat::axisAngle({0.0f, 0.0f, 1.0f}, t.rotation);
    out.scale = {t.scale.x, t.scale.y, 1.0f};
    return out;
}

Transform2D to2D(const Transform3D& t) {
    Transform2D out;
    out.position = {t.position.x, t.position.y};
    // The rotation's turn around Z: where it sends the X axis, seen on XY.
    const Vec3 x = rotate(t.rotation, kRight);
    out.rotation = std::atan2(x.y, x.x);
    out.scale = {t.scale.x, t.scale.y};
    return out;
}

/// Updates one child from its parent's world transform, then its children.
void propagate(World& world, Entity child, int depth) {
    // Depth guard: setParent refuses cycles, but a corrupt hierarchy must not hang.
    if (depth > 4096) {
        return;
    }
    const Entity parent = world.parentOf(child);
    if (world.has<Transform3D>(child)) {
        const Transform3D parentWorld = worldTransform3D(world, parent);
        if (!world.has<TransformSync>(child)) {
            world.add<TransformSync>(child);
        }
        if (!world.has<LocalTransform3D>(child)) {
            world.add<LocalTransform3D>(child,
                                        relative(parentWorld, *world.get<Transform3D>(child)));
        }
        Transform3D& t = *world.get<Transform3D>(child);
        TransformSync& sync = *world.get<TransformSync>(child);
        LocalTransform3D& local = *world.get<LocalTransform3D>(child);
        if (sync.synced && !(t == sync.last3D)) {
            local = relative(parentWorld, t); // moved by someone else: stay there
        }
        t = compose(parentWorld, local);
        sync.last3D = t;
        sync.synced = true;
    } else if (world.has<Transform2D>(child)) {
        const Transform2D parentWorld = worldTransform2D(world, parent);
        if (!world.has<TransformSync>(child)) {
            world.add<TransformSync>(child);
        }
        if (!world.has<LocalTransform2D>(child)) {
            world.add<LocalTransform2D>(child,
                                        relative(parentWorld, *world.get<Transform2D>(child)));
        }
        Transform2D& t = *world.get<Transform2D>(child);
        TransformSync& sync = *world.get<TransformSync>(child);
        LocalTransform2D& local = *world.get<LocalTransform2D>(child);
        if (sync.synced && !(t == sync.last2D)) {
            local = relative(parentWorld, t);
        }
        t = compose(parentWorld, local);
        sync.last2D = t;
        sync.synced = true;
    }
    for (const Entity grandchild : world.childrenOf(child)) {
        propagate(world, grandchild, depth + 1);
    }
}

} // namespace

Transform3D worldTransform3D(const World& world, Entity entity) {
    for (Entity e = entity; world.alive(e); e = world.parentOf(e)) {
        if (const auto* t = world.get<Transform3D>(e)) {
            return *t;
        }
        if (const auto* t = world.get<Transform2D>(e)) {
            return to3D(*t);
        }
    }
    return {};
}

Transform2D worldTransform2D(const World& world, Entity entity) {
    for (Entity e = entity; world.alive(e); e = world.parentOf(e)) {
        if (const auto* t = world.get<Transform2D>(e)) {
            return *t;
        }
        if (const auto* t = world.get<Transform3D>(e)) {
            return to2D(*t);
        }
    }
    return {};
}

void updateTransforms(World& world, Entity root) {
    if (!world.alive(root)) {
        return;
    }
    // Copy: a child's update never changes the list, but stay safe.
    const std::vector<Entity> children = world.childrenOf(root);
    for (const Entity child : children) {
        propagate(world, child, 0);
    }
}

void updateTransforms(World& world) {
    for (const Entity e : world.query<detail::HierarchyNode>()) {
        if (!world.parentOf(e).valid()) {
            updateTransforms(world, e);
        }
    }
}

bool World::setParent(Entity child, Entity parent, bool keepWorldTransform) {
    if (!alive(child)) {
        return false;
    }
    if (parent.valid() && (!alive(parent) || parent == child || isDescendant(parent, child))) {
        return false;
    }
    const Entity old = parentOf(child);
    if (old != parent) {
        if (auto* oldNode = get<detail::HierarchyNode>(old)) {
            std::erase(oldNode->children, child);
            if (oldNode->children.empty() && !oldNode->parent.valid()) {
                remove<detail::HierarchyNode>(old);
            }
        }
        if (parent.valid()) {
            if (get<detail::HierarchyNode>(parent) == nullptr) {
                add<detail::HierarchyNode>(parent);
            }
            get<detail::HierarchyNode>(parent)->children.push_back(child);
        }
        if (get<detail::HierarchyNode>(child) == nullptr) {
            add<detail::HierarchyNode>(child);
        }
        auto* node = get<detail::HierarchyNode>(child);
        node->parent = parent;
        if (!parent.valid() && node->children.empty()) {
            remove<detail::HierarchyNode>(child);
        }
    }

    remove<TransformSync>(child);
    if (!parent.valid()) {
        // A root's transform is its world transform: nothing to keep.
        remove<LocalTransform2D>(child);
        remove<LocalTransform3D>(child);
        return true;
    }
    TransformSync sync;
    if (const auto* t = get<Transform3D>(child)) {
        remove<LocalTransform2D>(child);
        if (keepWorldTransform) {
            add<LocalTransform3D>(child, relative(worldTransform3D(*this, parent), *t));
            sync.last3D = *t;
            sync.synced = true;
        } else {
            add<LocalTransform3D>(child, LocalTransform3D{t->position, t->rotation, t->scale});
        }
    } else if (const auto* t2 = get<Transform2D>(child)) {
        remove<LocalTransform3D>(child);
        if (keepWorldTransform) {
            add<LocalTransform2D>(child, relative(worldTransform2D(*this, parent), *t2));
            sync.last2D = *t2;
            sync.synced = true;
        } else {
            add<LocalTransform2D>(child, LocalTransform2D{t2->position, t2->rotation, t2->scale});
        }
    } else {
        remove<LocalTransform2D>(child);
        remove<LocalTransform3D>(child);
    }
    add<TransformSync>(child, sync);
    return true;
}

} // namespace splitter
