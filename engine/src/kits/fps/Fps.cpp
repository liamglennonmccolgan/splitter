#include "splitter/kits/fps/Fps.hpp"

#include "splitter/camera/CameraRigs.hpp"
#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/physics/Physics.hpp"
#include "splitter/platform/Input.hpp"

#include <cmath>

namespace splitter::fps {

void registerComponents(ComponentRegistry& registry) {
    registry.add<FpsController>("FpsController")
        .field("walkSpeed", &FpsController::walkSpeed)
        .field("sprintSpeed", &FpsController::sprintSpeed)
        .field("airControl", &FpsController::airControl)
        .field("camera", &FpsController::camera)
        .field("forwardAction", &FpsController::forwardAction)
        .field("backAction", &FpsController::backAction)
        .field("leftAction", &FpsController::leftAction)
        .field("rightAction", &FpsController::rightAction)
        .field("jumpAction", &FpsController::jumpAction)
        .field("sprintAction", &FpsController::sprintAction);
}

namespace {

/// Heading of the controller's camera, or 0 when there is none.
float cameraYaw(World& world, const FpsController& controller) {
    if (!controller.camera.empty()) {
        const auto* rig = world.get<FirstPersonCamera>(world.findByName(controller.camera));
        return rig != nullptr ? rig->yaw : 0.0f;
    }
    float yaw = 0.0f;
    bool found = false;
    world.each<FirstPersonCamera>([&](Entity, FirstPersonCamera& rig) {
        if (!found) {
            yaw = rig.yaw;
            found = true;
        }
    });
    return yaw;
}

} // namespace

void updateControllers(World& world, const Input& input, float dt) {
    world.each<FpsController, CharacterController>(
        [&](Entity, FpsController& fc, CharacterController& cc) {
            const Quat heading = Quat::fromEuler({0.0f, cameraYaw(world, fc), 0.0f});
            const Vec3 forward = rotate(heading, kForward);
            const Vec3 right = rotate(heading, kRight);
            Vec3 wish = forward * input.actionAxis(fc.backAction, fc.forwardAction) +
                        right * input.actionAxis(fc.leftAction, fc.rightAction);
            if (lengthSquared(wish) > 1.0f) {
                wish = normalize(wish);
            }
            const float speed = input.actionDown(fc.sprintAction) ? fc.sprintSpeed : fc.walkSpeed;
            wish = wish * speed;
            if (cc.onGround) {
                cc.move = wish;
            } else {
                const Vec3 current{cc.velocity.x, 0.0f, cc.velocity.z};
                // airControl 1 reaches the wanted speed in about a tenth of a second.
                const float blend = 1.0f - std::exp(-clamp(fc.airControl, 0.0f, 1.0f) * 30.0f * dt);
                cc.move = lerp(current, wish, blend);
            }
            if (input.actionPressed(fc.jumpAction)) {
                cc.jump = true;
            }
        });
}

} // namespace splitter::fps
