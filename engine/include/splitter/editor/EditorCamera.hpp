#pragma once
// The editor's own cameras, separate from the game's, so looking around a
// level never moves the game camera that the scene file saves.
//
// Pixel arguments are relative to the scene view's top-left corner, and
// `viewport` is the scene view's size in pixels.

#include "splitter/core/Math3D.hpp"
#include "splitter/render/Renderer2D.hpp"
#include "splitter/render/Renderer3D.hpp"

#include <optional>

namespace splitter {

class World;

/// Pans and zooms over the 2D (XY) plane.
struct EditorCamera2D {
    Vec2 center;
    /// World units visible from the top to the bottom of the view.
    float viewHeight = 12.0f;

    /// Starts where the scene's first Camera2D looks, if it has one.
    void matchSceneCamera(World& world);
    /// Drags the world by a mouse movement in pixels (the point under the cursor follows it).
    void pan(Vec2 deltaPixels, Vec2 viewport);
    /// Zooms by mouse wheel steps (+ is in), keeping the point under `pixel` fixed.
    void zoomAt(float steps, Vec2 pixel, Vec2 viewport);
    /// Centers on a rectangle (x, y = bottom-left) and fits it with a margin.
    void frame(Rect bounds);

    [[nodiscard]] Vec2 screenToWorld(Vec2 pixel, Vec2 viewport) const;
    [[nodiscard]] Vec2 worldToScreen(Vec2 world, Vec2 viewport) const;
    [[nodiscard]] CameraView view(Color clearColor) const;
    /// View and projection matrices matching Renderer2D, for gizmos.
    [[nodiscard]] Mat4 viewMatrix() const;
    [[nodiscard]] Mat4 projection(Vec2 viewport) const;
};

/// Orbits a focus point: right-drag turns, middle-drag pans, the wheel zooms,
/// and flying (WASD) moves the focus.
struct EditorCamera3D {
    Vec3 focus;
    float yaw = 0.0f;
    float pitch = degreesToRadians(-30.0f);
    float distance = 15.0f;
    float fieldOfView = degreesToRadians(60.0f);
    bool orthographic = false;
    float nearPlane = 0.05f;
    float farPlane = 2000.0f;

    /// Starts from the scene's first Camera3D: same eye and direction.
    void matchSceneCamera(World& world);
    [[nodiscard]] Quat rotation() const;
    [[nodiscard]] Vec3 forward() const;
    [[nodiscard]] Vec3 eye() const;
    /// Turns the view by a mouse movement in pixels.
    void orbit(Vec2 deltaPixels);
    /// Moves the focus sideways and up so the point under the cursor follows it.
    void pan(Vec2 deltaPixels, Vec2 viewport);
    /// Moves toward (+) or away from the focus by mouse wheel steps.
    void zoom(float steps);
    /// Moves the focus in view space: x right, y up, z forward, in world units.
    void fly(Vec3 move);
    /// Centers on a box and backs off until it fits.
    void frame(const Aabb& bounds);

    [[nodiscard]] Mat4 viewMatrix() const;
    [[nodiscard]] Mat4 projection(Vec2 viewport) const;
    [[nodiscard]] View3D view(Vec2 viewport, Color clearColor) const;
    [[nodiscard]] Ray ray(Vec2 pixel, Vec2 viewport) const;
    [[nodiscard]] std::optional<Vec2> worldToScreen(Vec3 world, Vec2 viewport) const;
};

} // namespace splitter
