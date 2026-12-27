#include "splitter/camera/CameraRigs.hpp"

#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/platform/Input.hpp"
#include "splitter/render/Components3D.hpp"

#include <algorithm>
#include <cmath>

namespace splitter {

void registerCameraComponents(ComponentRegistry& registry) {
    registry.add<FirstPersonCamera>("FirstPersonCamera")
        .angle("yaw", &FirstPersonCamera::yaw)
        .angle("pitch", &FirstPersonCamera::pitch)
        .field("mouseSensitivity", &FirstPersonCamera::mouseSensitivity)
        .field("stickSpeed", &FirstPersonCamera::stickSpeed)
        .angle("pitchLimit", &FirstPersonCamera::pitchLimit)
        .field("invertY", &FirstPersonCamera::invertY)
        .field("flySpeed", &FirstPersonCamera::flySpeed)
        .field("follow", &FirstPersonCamera::follow)
        .field("offset", &FirstPersonCamera::offset);
    registry.add<OrbitCamera>("OrbitCamera")
        .field("target", &OrbitCamera::target)
        .field("focus", &OrbitCamera::focus)
        .field("offset", &OrbitCamera::offset)
        .angle("yaw", &OrbitCamera::yaw)
        .angle("pitch", &OrbitCamera::pitch)
        .field("distance", &OrbitCamera::distance)
        .field("minDistance", &OrbitCamera::minDistance)
        .field("maxDistance", &OrbitCamera::maxDistance)
        .field("zoomStep", &OrbitCamera::zoomStep)
        .field("rotateSpeed", &OrbitCamera::rotateSpeed)
        .field("followSharpness", &OrbitCamera::followSharpness);
    registry.add<RtsCamera>("RtsCamera")
        .field("focus", &RtsCamera::focus)
        .angle("yaw", &RtsCamera::yaw)
        .angle("pitch", &RtsCamera::pitch)
        .field("distance", &RtsCamera::distance)
        .field("minDistance", &RtsCamera::minDistance)
        .field("maxDistance", &RtsCamera::maxDistance)
        .field("zoomStep", &RtsCamera::zoomStep)
        .field("panSpeed", &RtsCamera::panSpeed)
        .field("rotateSpeed", &RtsCamera::rotateSpeed)
        .field("edgeScroll", &RtsCamera::edgeScroll)
        .field("edgeMargin", &RtsCamera::edgeMargin)
        .field("bounds", &RtsCamera::bounds);
}

namespace {

/// Applies wheel zoom to a distance, as a fraction of the current value.
float zoom(float distance, float wheel, float step, float lo, float hi) {
    if (wheel != 0.0f) {
        distance *= std::pow(1.0f - step, wheel);
    }
    return clamp(distance, lo, hi);
}

/// Places a camera `distance` from `focus`, looking at it from yaw and pitch
/// (pitch is the angle below the horizon).
void placeLookingAt(Transform3D& t, Camera3D* cam, Vec3 focus, float yaw, float pitch,
                    float distance) {
    t.rotation = Quat::fromEuler({-pitch, yaw, 0.0f});
    t.position = focus - t.forward() * distance;
    if (cam != nullptr && cam->orthographic) {
        // No perspective, so zoom by changing how much of the world fits on screen.
        cam->viewHeight = distance;
    }
}

void updateFirstPerson(World& world, const Input& input, float dt) {
    world.each<FirstPersonCamera, Transform3D>([&](Entity, FirstPersonCamera& rig, Transform3D& t) {
        const Vec2 mouse = input.mouseDelta();
        const float invert = rig.invertY ? -1.0f : 1.0f;
        rig.yaw -= mouse.x * rig.mouseSensitivity;
        rig.pitch -= mouse.y * rig.mouseSensitivity * invert;
        rig.yaw -= input.actionAxis("lookLeft", "lookRight") * rig.stickSpeed * dt;
        rig.pitch += input.actionAxis("lookDown", "lookUp") * rig.stickSpeed * dt * invert;
        rig.pitch = clamp(rig.pitch, -rig.pitchLimit, rig.pitchLimit);
        // Keep yaw in (-pi, pi] so saved scenes stay readable.
        rig.yaw = std::remainder(rig.yaw, 2.0f * kPi);
        t.rotation = Quat::fromEuler({rig.pitch, rig.yaw, 0.0f});

        if (!rig.follow.empty()) {
            const Entity target = world.findByName(rig.follow);
            if (const auto* followed = world.get<Transform3D>(target)) {
                t.position = followed->position + rig.offset;
                return;
            }
        }
        if (rig.flySpeed > 0.0f) {
            const Vec3 move = t.forward() * input.actionAxis("moveBack", "moveForward") +
                              t.right() * input.actionAxis("moveLeft", "moveRight") +
                              kUp * input.actionAxis("moveDown", "moveUp");
            if (lengthSquared(move) > 1.0f) {
                t.position += normalize(move) * (rig.flySpeed * dt);
            } else {
                t.position += move * (rig.flySpeed * dt);
            }
        }
    });
}

void updateOrbit(World& world, const Input& input, float dt) {
    world.each<OrbitCamera, Transform3D>([&](Entity e, OrbitCamera& rig, Transform3D& t) {
        if (!rig.target.empty()) {
            const Entity target = world.findByName(rig.target);
            if (const auto* tt = target.valid() ? world.get<Transform3D>(target) : nullptr) {
                const Vec3 goal = tt->position + rig.offset;
                const float k =
                    rig.followSharpness <= 0.0f ? 1.0f : 1.0f - std::exp(-rig.followSharpness * dt);
                rig.focus = lerp(rig.focus, goal, k);
            }
        }
        rig.yaw += input.actionAxis("rotateRight", "rotateLeft") * rig.rotateSpeed * dt;
        rig.yaw -= input.twist(); // the scene turns with the fingers
        rig.distance =
            zoom(rig.distance, input.wheel(), rig.zoomStep, rig.minDistance, rig.maxDistance);
        placeLookingAt(t, world.get<Camera3D>(e), rig.focus, rig.yaw, rig.pitch, rig.distance);
    });
}

/// How much of the ground at the camera's focus one pixel of the viewport shows, across.
float metersPerPixel(const Camera3D* cam, const RtsCamera& rig, Vec2 viewport) {
    if (cam == nullptr) {
        return 0.0f;
    }
    const float height =
        cam->orthographic ? rig.distance : 2.0f * rig.distance * std::tan(cam->fieldOfView * 0.5f);
    return height / std::max(viewport.y, 1.0f);
}

void updateRts(World& world, const Input& input, const CameraRigContext& ctx, float dt) {
    world.each<RtsCamera, Transform3D>([&](Entity e, RtsCamera& rig, Transform3D& t) {
        rig.yaw += input.actionAxis("rotateRight", "rotateLeft") * rig.rotateSpeed * dt;
        rig.yaw -= input.twist();
        rig.distance =
            zoom(rig.distance, input.wheel(), rig.zoomStep, rig.minDistance, rig.maxDistance);

        Vec2 pan{input.actionAxis("panLeft", "panRight"),
                 input.actionAxis("panBack", "panForward")};
        if (rig.edgeScroll && ctx.pointerInside) {
            const Vec2 m = input.mousePosition();
            if (m.x <= rig.edgeMargin) {
                pan.x = -1.0f;
            } else if (m.x >= ctx.viewport.x - rig.edgeMargin) {
                pan.x = 1.0f;
            }
            if (m.y <= rig.edgeMargin) {
                pan.y = 1.0f;
            } else if (m.y >= ctx.viewport.y - rig.edgeMargin) {
                pan.y = -1.0f;
            }
        }
        // Pan along the ground, relative to the camera's heading, faster when zoomed out.
        const Vec3 forward{-std::sin(rig.yaw), 0.0f, -std::cos(rig.yaw)};
        const Vec3 right{std::cos(rig.yaw), 0.0f, -std::sin(rig.yaw)};
        const float speed = rig.panSpeed * (rig.distance / 30.0f) * dt;
        rig.focus += (right * pan.x + forward * pan.y) * speed;
        // Two fingers drag the ground along with them.
        const Vec2 drag = input.pan() * metersPerPixel(world.get<Camera3D>(e), rig, ctx.viewport);
        rig.focus += right * -drag.x + forward * (drag.y / std::max(std::sin(rig.pitch), 0.2f));
        if (rig.bounds.w > 0.0f && rig.bounds.h > 0.0f) {
            rig.focus.x = clamp(rig.focus.x, rig.bounds.x, rig.bounds.x + rig.bounds.w);
            rig.focus.z = clamp(rig.focus.z, rig.bounds.y, rig.bounds.y + rig.bounds.h);
        }
        placeLookingAt(t, world.get<Camera3D>(e), rig.focus, rig.yaw, rig.pitch, rig.distance);
    });
}

} // namespace

void updateCameraRigs(World& world, const Input& input, const CameraRigContext& context, float dt) {
    updateFirstPerson(world, input, dt);
    updateOrbit(world, input, dt);
    updateRts(world, input, context, dt);
}

} // namespace splitter
