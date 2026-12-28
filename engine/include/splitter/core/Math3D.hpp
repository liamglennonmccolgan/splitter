#pragma once
// 3D math: vectors, quaternions, 4x4 matrices, boxes, rays, and frustums.
//
// Conventions (see docs/ARCHITECTURE.md): right-handed, Y up, -Z forward,
// 1 unit = 1 meter. Matrices are column-major and multiply column vectors
// (`clip = proj * view * model * point`). Projection matrices map depth to
// [0, 1], which is what the SDL GPU API (Vulkan, Direct3D 12, Metal) expects.

#include "splitter/core/Math.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <optional>

namespace splitter {

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    friend constexpr Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
    friend constexpr Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
    friend constexpr Vec3 operator-(Vec3 a) { return {-a.x, -a.y, -a.z}; }
    friend constexpr Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
    friend constexpr Vec3 operator*(float s, Vec3 a) { return {a.x * s, a.y * s, a.z * s}; }
    friend constexpr Vec3 operator/(Vec3 a, float s) { return {a.x / s, a.y / s, a.z / s}; }
    friend constexpr bool operator==(Vec3 a, Vec3 b) = default;
    constexpr Vec3& operator+=(Vec3 o) {
        x += o.x;
        y += o.y;
        z += o.z;
        return *this;
    }
    constexpr Vec3& operator-=(Vec3 o) {
        x -= o.x;
        y -= o.y;
        z -= o.z;
        return *this;
    }
    constexpr Vec3& operator*=(float s) {
        x *= s;
        y *= s;
        z *= s;
        return *this;
    }
};

struct Vec4 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;
    friend constexpr bool operator==(Vec4 a, Vec4 b) = default;
};

constexpr float dot(Vec3 a, Vec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
constexpr Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
/// Component-wise product.
constexpr Vec3 mul(Vec3 a, Vec3 b) {
    return {a.x * b.x, a.y * b.y, a.z * b.z};
}
inline float length(Vec3 v) {
    return std::sqrt(dot(v, v));
}
constexpr float lengthSquared(Vec3 v) {
    return dot(v, v);
}
inline float distance(Vec3 a, Vec3 b) {
    return length(a - b);
}
/// Unit vector in the same direction, or zero for a zero vector.
inline Vec3 normalize(Vec3 v) {
    const float len = length(v);
    return len > 1e-12f ? v / len : Vec3{};
}
constexpr Vec3 lerp(Vec3 a, Vec3 b, float t) {
    return {lerp(a.x, b.x, t), lerp(a.y, b.y, t), lerp(a.z, b.z, t)};
}
inline Vec3 min(Vec3 a, Vec3 b) {
    return {std::fmin(a.x, b.x), std::fmin(a.y, b.y), std::fmin(a.z, b.z)};
}
inline Vec3 max(Vec3 a, Vec3 b) {
    return {std::fmax(a.x, b.x), std::fmax(a.y, b.y), std::fmax(a.z, b.z)};
}

/// The world's axes, named for readability at call sites.
inline constexpr Vec3 kRight{1.0f, 0.0f, 0.0f};
inline constexpr Vec3 kUp{0.0f, 1.0f, 0.0f};
inline constexpr Vec3 kForward{0.0f, 0.0f, -1.0f};

struct Mat4;

/// A rotation. Always unit length when built with the functions below.
struct Quat {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 1.0f;

    friend constexpr bool operator==(Quat a, Quat b) = default;

    /// Rotation of `radians` around `axis` (any length but zero).
    static Quat axisAngle(Vec3 axis, float radians);
    /// Euler angles in radians, applied yaw (Y), then pitch (X), then roll (Z),
    /// each around the already-rotated axes. A camera with yaw and pitch only
    /// turns left/right, then looks up/down, and never rolls.
    static Quat fromEuler(Vec3 pitchYawRoll);
    /// Rotation that turns -Z (forward) toward `forward` with +Y as close to `up` as possible.
    static Quat lookRotation(Vec3 forward, Vec3 up = kUp);
    /// The shortest rotation that turns the direction `from` toward `to`.
    static Quat between(Vec3 from, Vec3 to);
    /// The rotation part of a transform matrix (scale is ignored).
    static Quat fromMatrix(const Mat4& m);
};

/// Hamilton product: applying `b` first, then `a`.
Quat operator*(Quat a, Quat b);
/// Rotates a vector.
Vec3 rotate(Quat q, Vec3 v);
Quat conjugate(Quat q);
Quat normalize(Quat q);
/// Shortest-path interpolation, renormalized (fast and good enough for animation steps).
Quat nlerp(Quat a, Quat b, float t);
/// Shortest-path spherical interpolation: constant angular speed.
Quat slerp(Quat a, Quat b, float t);
/// Inverse of Quat::fromEuler: {pitch, yaw, roll} in radians, pitch in [-pi/2, pi/2].
Vec3 toEuler(Quat q);

/// 4x4 matrix, column-major: element (row r, column c) is m[c * 4 + r].
struct Mat4 {
    std::array<float, 16> m{1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
                            0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};

    [[nodiscard]] constexpr float at(int row, int col) const {
        return m[static_cast<std::size_t>(col * 4 + row)];
    }
    constexpr float& at(int row, int col) { return m[static_cast<std::size_t>(col * 4 + row)]; }

    static Mat4 identity() { return {}; }
    static Mat4 translation(Vec3 t);
    static Mat4 scaling(Vec3 s);
    static Mat4 rotation(Quat q);
    /// Translation * rotation * scale: the usual object-to-world transform.
    static Mat4 trs(Vec3 position, Quat rotation, Vec3 scale);
    /// Perspective projection looking down -Z. Depth maps to [0, 1].
    static Mat4 perspective(float fovYRadians, float aspect, float nearZ, float farZ);
    /// Orthographic projection looking down -Z. Depth maps to [0, 1].
    static Mat4 orthographic(float left, float right, float bottom, float top, float nearZ,
                             float farZ);
    /// View matrix for a camera at `eye` looking at `target`.
    static Mat4 lookAt(Vec3 eye, Vec3 target, Vec3 up = kUp);
};

Mat4 operator*(const Mat4& a, const Mat4& b);
Vec4 operator*(const Mat4& a, Vec4 v);
/// Transforms a point (w = 1), dividing by w if the matrix is projective.
Vec3 transformPoint(const Mat4& m, Vec3 p);
/// Transforms a direction (w = 0); translation is ignored.
Vec3 transformDirection(const Mat4& m, Vec3 d);
Mat4 transpose(const Mat4& m);
/// General inverse. Returns identity for a singular matrix.
Mat4 inverse(const Mat4& m);
/// Splits a translation-rotation-scale matrix (Mat4::trs) back into its parts.
void decompose(const Mat4& m, Vec3& position, Quat& rotation, Vec3& scale);

/// Axis-aligned bounding box. Empty (min > max) until a point is added.
struct Aabb {
    Vec3 min{1e30f, 1e30f, 1e30f};
    Vec3 max{-1e30f, -1e30f, -1e30f};

    [[nodiscard]] bool empty() const { return min.x > max.x; }
    void add(Vec3 p) {
        min = splitter::min(min, p);
        max = splitter::max(max, p);
    }
    [[nodiscard]] Vec3 center() const { return (min + max) * 0.5f; }
    [[nodiscard]] Vec3 extents() const { return (max - min) * 0.5f; }
    [[nodiscard]] bool contains(Vec3 p) const {
        return p.x >= min.x && p.y >= min.y && p.z >= min.z && p.x <= max.x && p.y <= max.y &&
               p.z <= max.z;
    }
};

/// The box that encloses `box` after transforming it by `m`.
Aabb transformAabb(const Mat4& m, const Aabb& box);

/// Points p with dot(normal, p) + d = 0. `normal` is unit length.
struct Plane {
    Vec3 normal = kUp;
    float d = 0.0f;
    [[nodiscard]] float distanceTo(Vec3 p) const { return dot(normal, p) + d; }
    static Plane fromPointNormal(Vec3 point, Vec3 normal);
};

/// A half-line: every origin + direction * t for t >= 0. `direction` is unit length.
struct Ray {
    Vec3 origin;
    Vec3 direction = kForward;
    [[nodiscard]] Vec3 at(float t) const { return origin + direction * t; }
};

/// Distance along the ray to the plane, or nullopt if it misses (parallel or behind).
std::optional<float> intersect(const Ray& ray, const Plane& plane);
/// Distance along the ray to the box (0 if the origin is inside), or nullopt.
std::optional<float> intersect(const Ray& ray, const Aabb& box);

/// The six planes of a view volume, normals pointing inward.
struct Frustum {
    std::array<Plane, 6> planes{};

    /// Extracts the planes from a projection * view matrix (depth in [0, 1]).
    static Frustum fromMatrix(const Mat4& viewProjection);
    /// False only if the box is certainly outside (conservative).
    [[nodiscard]] bool intersects(const Aabb& box) const;
};

/// Ray through a pixel. `screen` is in pixels (origin top-left, +Y down),
/// `viewport` is the output size, and `inverseViewProjection` is
/// inverse(projection * view). Works for perspective and orthographic cameras.
Ray screenRay(const Mat4& inverseViewProjection, Vec2 screen, Vec2 viewport);

/// Projects a world point to pixels (origin top-left). nullopt if behind the camera.
std::optional<Vec2> worldToScreen(const Mat4& viewProjection, Vec3 world, Vec2 viewport);

} // namespace splitter
