#pragma once

#include <cmath>

namespace splitter {

/// 2D vector in world units (or pixels, for screen-space values).
struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;

    friend constexpr Vec2 operator+(Vec2 a, Vec2 b) { return {a.x + b.x, a.y + b.y}; }
    friend constexpr Vec2 operator-(Vec2 a, Vec2 b) { return {a.x - b.x, a.y - b.y}; }
    friend constexpr Vec2 operator*(Vec2 a, float s) { return {a.x * s, a.y * s}; }
    friend constexpr Vec2 operator*(float s, Vec2 a) { return {a.x * s, a.y * s}; }
    friend constexpr bool operator==(Vec2 a, Vec2 b) = default;
    constexpr Vec2& operator+=(Vec2 o) {
        x += o.x;
        y += o.y;
        return *this;
    }
};

/// Linear RGBA color, each channel in [0, 1].
struct Color {
    float r = 1.0f;
    float g = 1.0f;
    float b = 1.0f;
    float a = 1.0f;
    friend constexpr bool operator==(Color, Color) = default;
};

/// Axis-aligned rectangle. For texture regions the units are pixels with the
/// origin at the image's top-left; for world-space boxes `x, y` is the
/// bottom-left corner in world units.
struct Rect {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    friend constexpr bool operator==(Rect, Rect) = default;
};

inline constexpr float kPi = 3.14159265358979323846f;

constexpr float degreesToRadians(float degrees) {
    return degrees * (kPi / 180.0f);
}
constexpr float radiansToDegrees(float radians) {
    return radians * (180.0f / kPi);
}

constexpr float lerp(float a, float b, float t) {
    return a + (b - a) * t;
}
constexpr Vec2 lerp(Vec2 a, Vec2 b, float t) {
    return {lerp(a.x, b.x, t), lerp(a.y, b.y, t)};
}

constexpr float clamp(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

/// Moves `current` toward `target` by at most `maxDelta`.
inline float approach(float current, float target, float maxDelta) {
    if (std::abs(target - current) <= maxDelta) {
        return target;
    }
    return current + (target > current ? maxDelta : -maxDelta);
}

} // namespace splitter
