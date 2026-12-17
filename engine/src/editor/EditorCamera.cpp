#include "splitter/editor/EditorCamera.hpp"

#include "splitter/camera/CameraRigs.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/render/Components.hpp"
#include "splitter/render/Components3D.hpp"

#include <algorithm>
#include <cmath>

namespace splitter {

namespace {
/// How much one wheel step zooms.
constexpr float kZoomFactor = 1.15f;
/// Radians turned per pixel of mouse movement.
constexpr float kOrbitSpeed = 0.006f;

float aspectOf(Vec2 viewport) {
    return viewport.y > 0.0f ? viewport.x / viewport.y : 1.0f;
}
} // namespace

// --- 2D -----------------------------------------------------------------------------------

void EditorCamera2D::matchSceneCamera(World& world) {
    world.each<Camera2D, Transform2D>([&](Entity, Camera2D& cam, Transform2D& t) {
        center = t.position;
        viewHeight = cam.viewHeight;
    });
}

void EditorCamera2D::pan(Vec2 deltaPixels, Vec2 viewport) {
    const float unitsPerPixel = viewHeight / std::max(viewport.y, 1.0f);
    center.x -= deltaPixels.x * unitsPerPixel;
    center.y += deltaPixels.y * unitsPerPixel;
}

void EditorCamera2D::zoomAt(float steps, Vec2 pixel, Vec2 viewport) {
    const Vec2 before = screenToWorld(pixel, viewport);
    viewHeight = std::clamp(viewHeight / std::pow(kZoomFactor, steps), 0.05f, 100000.0f);
    const Vec2 after = screenToWorld(pixel, viewport);
    center = center + (before - after);
}

void EditorCamera2D::frame(Rect bounds) {
    center = {bounds.x + bounds.w * 0.5f, bounds.y + bounds.h * 0.5f};
    viewHeight = std::max({bounds.h * 1.5f, bounds.w * 0.9f, 2.0f});
}

Vec2 EditorCamera2D::screenToWorld(Vec2 pixel, Vec2 viewport) const {
    const float ppu = std::max(viewport.y, 1.0f) / viewHeight;
    return {(pixel.x - viewport.x * 0.5f) / ppu + center.x,
            center.y - (pixel.y - viewport.y * 0.5f) / ppu};
}

Vec2 EditorCamera2D::worldToScreen(Vec2 world, Vec2 viewport) const {
    const float ppu = std::max(viewport.y, 1.0f) / viewHeight;
    return {(world.x - center.x) * ppu + viewport.x * 0.5f,
            (center.y - world.y) * ppu + viewport.y * 0.5f};
}

CameraView EditorCamera2D::view(Color clearColor) const {
    CameraView v;
    v.center = center;
    v.viewHeight = viewHeight;
    v.clearColor = clearColor;
    return v;
}

Mat4 EditorCamera2D::viewMatrix() const {
    return Mat4::translation({-center.x, -center.y, -10.0f});
}

Mat4 EditorCamera2D::projection(Vec2 viewport) const {
    const float h = viewHeight * 0.5f;
    const float w = h * aspectOf(viewport);
    return Mat4::orthographic(-w, w, -h, h, 0.1f, 100.0f);
}

// --- 3D -----------------------------------------------------------------------------------

void EditorCamera3D::matchSceneCamera(World& world) {
    bool found = false;
    world.each<Camera3D, Transform3D>([&](Entity e, Camera3D& cam, Transform3D& t) {
        if (found) {
            return;
        }
        found = true;
        fieldOfView = cam.fieldOfView;
        orthographic = cam.orthographic;
        // Rigs place the camera only once the game runs, so read where they would put it.
        if (const auto* orbitRig = world.get<OrbitCamera>(e)) {
            focus = orbitRig->focus;
            if (const Entity target = world.findByName(orbitRig->target); target != kNullEntity) {
                if (const auto* tt = world.get<Transform3D>(target)) {
                    focus = tt->position + orbitRig->offset;
                }
            }
            yaw = orbitRig->yaw;
            pitch = -orbitRig->pitch;
            distance = orbitRig->distance;
            return;
        }
        if (const auto* fp = world.get<FirstPersonCamera>(e)) {
            Vec3 eyePosition = t.position;
            if (const Entity followed = world.findByName(fp->follow); followed != kNullEntity) {
                if (const auto* ft = world.get<Transform3D>(followed)) {
                    eyePosition = ft->position + fp->offset;
                }
            }
            yaw = fp->yaw;
            pitch = fp->pitch;
            distance = 8.0f;
            focus = eyePosition + forward() * distance;
            return;
        }
        if (const auto* rts = world.get<RtsCamera>(e)) {
            focus = rts->focus;
            yaw = rts->yaw;
            pitch = -rts->pitch;
            distance = rts->distance;
            return;
        }
        const Vec3 dir = t.forward();
        pitch = std::asin(std::clamp(dir.y, -1.0f, 1.0f));
        yaw = std::atan2(-dir.x, -dir.z);
        // Focus where the view meets the ground, or a little ahead if it never does.
        distance = 15.0f;
        if (dir.y < -0.05f) {
            distance = std::clamp(-t.position.y / dir.y, 2.0f, 200.0f);
        }
        if (orthographic) {
            distance = std::max(distance, cam.viewHeight);
        }
        focus = t.position + dir * distance;
    });
}

Quat EditorCamera3D::rotation() const {
    return Quat::fromEuler({pitch, yaw, 0.0f});
}

Vec3 EditorCamera3D::forward() const {
    return rotate(rotation(), kForward);
}

Vec3 EditorCamera3D::eye() const {
    return focus - forward() * distance;
}

void EditorCamera3D::orbit(Vec2 deltaPixels) {
    yaw -= deltaPixels.x * kOrbitSpeed;
    pitch = std::clamp(pitch - deltaPixels.y * kOrbitSpeed, degreesToRadians(-89.0f),
                       degreesToRadians(89.0f));
}

void EditorCamera3D::pan(Vec2 deltaPixels, Vec2 viewport) {
    // World units per pixel at the focus distance.
    const float visibleHeight =
        orthographic ? distance : 2.0f * distance * std::tan(fieldOfView * 0.5f);
    const float scale = visibleHeight / std::max(viewport.y, 1.0f);
    const Quat r = rotation();
    focus = focus - rotate(r, kRight) * (deltaPixels.x * scale) +
            rotate(r, kUp) * (deltaPixels.y * scale);
}

void EditorCamera3D::zoom(float steps) {
    distance = std::clamp(distance / std::pow(kZoomFactor, steps), 0.2f, 5000.0f);
}

void EditorCamera3D::fly(Vec3 move) {
    const Quat r = rotation();
    focus =
        focus + rotate(r, kRight) * move.x + rotate(r, kUp) * move.y + rotate(r, kForward) * move.z;
}

void EditorCamera3D::frame(const Aabb& bounds) {
    focus = bounds.center();
    const float radius = std::max(length(bounds.extents()), 0.5f);
    distance = orthographic ? radius * 2.5f : radius / std::sin(fieldOfView * 0.5f) * 1.2f;
}

Mat4 EditorCamera3D::viewMatrix() const {
    return transpose(Mat4::rotation(rotation())) * Mat4::translation(-eye());
}

Mat4 EditorCamera3D::projection(Vec2 viewport) const {
    const float aspect = aspectOf(viewport);
    if (orthographic) {
        // The visible height follows the zoom distance, so the wheel works the same.
        const float h = distance * 0.5f;
        return Mat4::orthographic(-h * aspect, h * aspect, -h, h, -farPlane, farPlane);
    }
    return Mat4::perspective(fieldOfView, aspect, nearPlane, farPlane);
}

View3D EditorCamera3D::view(Vec2 viewport, Color clearColor) const {
    View3D v;
    v.view = viewMatrix();
    v.projection = projection(viewport);
    v.eye = eye();
    v.clearColor = clearColor;
    return v;
}

Ray EditorCamera3D::ray(Vec2 pixel, Vec2 viewport) const {
    return screenRay(inverse(projection(viewport) * viewMatrix()), pixel, viewport);
}

std::optional<Vec2> EditorCamera3D::worldToScreen(Vec3 world, Vec2 viewport) const {
    return splitter::worldToScreen(projection(viewport) * viewMatrix(), world, viewport);
}

} // namespace splitter
