#include "splitter/core/Math3D.hpp"

#include <algorithm>
#include <utility>

namespace splitter {

// --- Quat --------------------------------------------------------------------------------

Quat Quat::axisAngle(Vec3 axis, float radians) {
    const Vec3 n = normalize(axis);
    const float s = std::sin(radians * 0.5f);
    return {n.x * s, n.y * s, n.z * s, std::cos(radians * 0.5f)};
}

Quat Quat::between(Vec3 from, Vec3 to) {
    const Vec3 a = normalize(from);
    const Vec3 b = normalize(to);
    const float cosine = dot(a, b);
    if (cosine < -0.9999f) {
        // Opposite: half a turn around any axis at a right angle to them.
        const Vec3 side = std::abs(a.x) < 0.9f ? Vec3{1.0f, 0.0f, 0.0f} : Vec3{0.0f, 1.0f, 0.0f};
        return axisAngle(cross(a, side), kPi);
    }
    const Vec3 axis = cross(a, b);
    return normalize(Quat{axis.x, axis.y, axis.z, 1.0f + cosine});
}

Quat Quat::fromEuler(Vec3 pitchYawRoll) {
    return axisAngle(kUp, pitchYawRoll.y) * axisAngle(kRight, pitchYawRoll.x) *
           axisAngle({0.0f, 0.0f, 1.0f}, pitchYawRoll.z);
}

Quat Quat::lookRotation(Vec3 forward, Vec3 up) {
    const Vec3 f = normalize(forward);
    if (lengthSquared(f) == 0.0f) {
        return {};
    }
    Vec3 r = cross(f, up);
    if (lengthSquared(r) < 1e-10f) {
        // Looking straight along `up`: any perpendicular will do.
        r = cross(f, std::abs(f.x) < 0.9f ? kRight : Vec3{0.0f, 0.0f, 1.0f});
    }
    r = normalize(r);
    const Vec3 u = cross(r, f);
    // Columns of the rotation matrix are the rotated axes: X = r, Y = u, Z = -f.
    Mat4 m;
    m.at(0, 0) = r.x;
    m.at(1, 0) = r.y;
    m.at(2, 0) = r.z;
    m.at(0, 1) = u.x;
    m.at(1, 1) = u.y;
    m.at(2, 1) = u.z;
    m.at(0, 2) = -f.x;
    m.at(1, 2) = -f.y;
    m.at(2, 2) = -f.z;
    return fromMatrix(m);
}

Quat Quat::fromMatrix(const Mat4& matrix) {
    // Strip scale: normalize the three basis columns.
    Mat4 m;
    for (int col = 0; col < 3; ++col) {
        const Vec3 axis = normalize(Vec3{matrix.at(0, col), matrix.at(1, col), matrix.at(2, col)});
        m.at(0, col) = axis.x;
        m.at(1, col) = axis.y;
        m.at(2, col) = axis.z;
    }
    // Standard matrix-to-quaternion conversion.
    const float trace = m.at(0, 0) + m.at(1, 1) + m.at(2, 2);
    Quat q;
    if (trace > 0.0f) {
        const float s = std::sqrt(trace + 1.0f) * 2.0f;
        q = {(m.at(2, 1) - m.at(1, 2)) / s, (m.at(0, 2) - m.at(2, 0)) / s,
             (m.at(1, 0) - m.at(0, 1)) / s, 0.25f * s};
    } else if (m.at(0, 0) > m.at(1, 1) && m.at(0, 0) > m.at(2, 2)) {
        const float s = std::sqrt(1.0f + m.at(0, 0) - m.at(1, 1) - m.at(2, 2)) * 2.0f;
        q = {0.25f * s, (m.at(0, 1) + m.at(1, 0)) / s, (m.at(0, 2) + m.at(2, 0)) / s,
             (m.at(2, 1) - m.at(1, 2)) / s};
    } else if (m.at(1, 1) > m.at(2, 2)) {
        const float s = std::sqrt(1.0f + m.at(1, 1) - m.at(0, 0) - m.at(2, 2)) * 2.0f;
        q = {(m.at(0, 1) + m.at(1, 0)) / s, 0.25f * s, (m.at(1, 2) + m.at(2, 1)) / s,
             (m.at(0, 2) - m.at(2, 0)) / s};
    } else {
        const float s = std::sqrt(1.0f + m.at(2, 2) - m.at(0, 0) - m.at(1, 1)) * 2.0f;
        q = {(m.at(0, 2) + m.at(2, 0)) / s, (m.at(1, 2) + m.at(2, 1)) / s, 0.25f * s,
             (m.at(1, 0) - m.at(0, 1)) / s};
    }
    return normalize(q);
}

Quat operator*(Quat a, Quat b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

Vec3 rotate(Quat q, Vec3 v) {
    // v' = v + 2w(u x v) + 2u x (u x v), with u the vector part.
    const Vec3 u{q.x, q.y, q.z};
    const Vec3 t = cross(u, v) * 2.0f;
    return v + t * q.w + cross(u, t);
}

Quat conjugate(Quat q) {
    return {-q.x, -q.y, -q.z, q.w};
}

Quat normalize(Quat q) {
    const float len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (len < 1e-12f) {
        return {};
    }
    return {q.x / len, q.y / len, q.z / len, q.w / len};
}

Quat nlerp(Quat a, Quat b, float t) {
    const float d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    const float sign = d < 0.0f ? -1.0f : 1.0f;
    return normalize({lerp(a.x, b.x * sign, t), lerp(a.y, b.y * sign, t), lerp(a.z, b.z * sign, t),
                      lerp(a.w, b.w * sign, t)});
}

Quat slerp(Quat a, Quat b, float t) {
    float d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (d < 0.0f) {
        b = {-b.x, -b.y, -b.z, -b.w};
        d = -d;
    }
    if (d > 0.9995f) {
        return nlerp(a, b, t); // nearly the same rotation: avoid dividing by ~0
    }
    const float angle = std::acos(d);
    const float s = std::sin(angle);
    const float wa = std::sin((1.0f - t) * angle) / s;
    const float wb = std::sin(t * angle) / s;
    return normalize(
        {a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb, a.w * wa + b.w * wb});
}

Vec3 toEuler(Quat q) {
    const Mat4 r = Mat4::rotation(normalize(q));
    // r = Ry(yaw) * Rx(pitch) * Rz(roll); see Quat::fromEuler.
    const float sinPitch = clamp(-r.at(1, 2), -1.0f, 1.0f);
    const float pitch = std::asin(sinPitch);
    if (std::abs(sinPitch) > 0.99999f) {
        // Gimbal lock: yaw and roll turn around the same axis, so put it all in yaw.
        return {pitch, std::atan2(-r.at(2, 0), r.at(0, 0)), 0.0f};
    }
    return {pitch, std::atan2(r.at(0, 2), r.at(2, 2)), std::atan2(r.at(1, 0), r.at(1, 1))};
}

// --- Mat4 --------------------------------------------------------------------------------

Mat4 Mat4::translation(Vec3 t) {
    Mat4 r;
    r.at(0, 3) = t.x;
    r.at(1, 3) = t.y;
    r.at(2, 3) = t.z;
    return r;
}

Mat4 Mat4::scaling(Vec3 s) {
    Mat4 r;
    r.at(0, 0) = s.x;
    r.at(1, 1) = s.y;
    r.at(2, 2) = s.z;
    return r;
}

Mat4 Mat4::rotation(Quat q) {
    const float xx = q.x * q.x;
    const float yy = q.y * q.y;
    const float zz = q.z * q.z;
    const float xy = q.x * q.y;
    const float xz = q.x * q.z;
    const float yz = q.y * q.z;
    const float wx = q.w * q.x;
    const float wy = q.w * q.y;
    const float wz = q.w * q.z;
    Mat4 r;
    r.at(0, 0) = 1.0f - 2.0f * (yy + zz);
    r.at(0, 1) = 2.0f * (xy - wz);
    r.at(0, 2) = 2.0f * (xz + wy);
    r.at(1, 0) = 2.0f * (xy + wz);
    r.at(1, 1) = 1.0f - 2.0f * (xx + zz);
    r.at(1, 2) = 2.0f * (yz - wx);
    r.at(2, 0) = 2.0f * (xz - wy);
    r.at(2, 1) = 2.0f * (yz + wx);
    r.at(2, 2) = 1.0f - 2.0f * (xx + yy);
    return r;
}

Mat4 Mat4::trs(Vec3 position, Quat rotation, Vec3 scale) {
    Mat4 r = Mat4::rotation(rotation);
    for (int row = 0; row < 3; ++row) {
        r.at(row, 0) *= scale.x;
        r.at(row, 1) *= scale.y;
        r.at(row, 2) *= scale.z;
    }
    r.at(0, 3) = position.x;
    r.at(1, 3) = position.y;
    r.at(2, 3) = position.z;
    return r;
}

Mat4 Mat4::perspective(float fovYRadians, float aspect, float nearZ, float farZ) {
    const float f = 1.0f / std::tan(fovYRadians * 0.5f);
    Mat4 r;
    r.m.fill(0.0f);
    r.at(0, 0) = f / aspect;
    r.at(1, 1) = f;
    r.at(2, 2) = farZ / (nearZ - farZ);
    r.at(2, 3) = nearZ * farZ / (nearZ - farZ);
    r.at(3, 2) = -1.0f;
    return r;
}

Mat4 Mat4::orthographic(float left, float right, float bottom, float top, float nearZ, float farZ) {
    Mat4 r;
    r.at(0, 0) = 2.0f / (right - left);
    r.at(1, 1) = 2.0f / (top - bottom);
    r.at(2, 2) = 1.0f / (nearZ - farZ);
    r.at(0, 3) = -(right + left) / (right - left);
    r.at(1, 3) = -(top + bottom) / (top - bottom);
    r.at(2, 3) = nearZ / (nearZ - farZ);
    return r;
}

Mat4 Mat4::lookAt(Vec3 eye, Vec3 target, Vec3 up) {
    const Quat q = Quat::lookRotation(target - eye, up);
    // The view matrix is the inverse of the camera's world transform.
    const Mat4 rotT = transpose(Mat4::rotation(q));
    return rotT * Mat4::translation(-eye);
}

Mat4 operator*(const Mat4& a, const Mat4& b) {
    Mat4 r;
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k) {
                sum += a.at(row, k) * b.at(k, col);
            }
            r.at(row, col) = sum;
        }
    }
    return r;
}

Vec4 operator*(const Mat4& a, Vec4 v) {
    return {a.at(0, 0) * v.x + a.at(0, 1) * v.y + a.at(0, 2) * v.z + a.at(0, 3) * v.w,
            a.at(1, 0) * v.x + a.at(1, 1) * v.y + a.at(1, 2) * v.z + a.at(1, 3) * v.w,
            a.at(2, 0) * v.x + a.at(2, 1) * v.y + a.at(2, 2) * v.z + a.at(2, 3) * v.w,
            a.at(3, 0) * v.x + a.at(3, 1) * v.y + a.at(3, 2) * v.z + a.at(3, 3) * v.w};
}

Vec3 transformPoint(const Mat4& m, Vec3 p) {
    const Vec4 r = m * Vec4{p.x, p.y, p.z, 1.0f};
    if (r.w != 1.0f && r.w != 0.0f) {
        return {r.x / r.w, r.y / r.w, r.z / r.w};
    }
    return {r.x, r.y, r.z};
}

Vec3 transformDirection(const Mat4& m, Vec3 d) {
    const Vec4 r = m * Vec4{d.x, d.y, d.z, 0.0f};
    return {r.x, r.y, r.z};
}

Mat4 transpose(const Mat4& m) {
    Mat4 r;
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            r.at(row, col) = m.at(col, row);
        }
    }
    return r;
}

Mat4 inverse(const Mat4& mat) {
    // Cofactor expansion (the classic MESA gluInvertMatrix layout, column-major).
    const auto& m = mat.m;
    std::array<float, 16> inv{};
    inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] +
             m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] -
             m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] +
             m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] -
              m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] -
             m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] +
             m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] -
             m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] +
              m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] +
             m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
    inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] -
             m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
    inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] +
              m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
    inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] -
              m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
    inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] -
             m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
    inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] +
             m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
    inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] -
              m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
    inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] +
              m[8] * m[1] * m[6] - m[8] * m[2] * m[5];

    const float det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
    if (std::abs(det) < 1e-20f) {
        return {};
    }
    Mat4 r;
    for (std::size_t i = 0; i < 16; ++i) {
        r.m[i] = inv[i] / det;
    }
    return r;
}

// --- Bounds, planes, rays -----------------------------------------------------------------

Aabb transformAabb(const Mat4& m, const Aabb& box) {
    if (box.empty()) {
        return box;
    }
    // Arvo's method: transform the center, then sum the absolute axis contributions.
    const Vec3 c = transformPoint(m, box.center());
    const Vec3 e = box.extents();
    Vec3 half;
    for (int row = 0; row < 3; ++row) {
        const float v = std::abs(m.at(row, 0)) * e.x + std::abs(m.at(row, 1)) * e.y +
                        std::abs(m.at(row, 2)) * e.z;
        (row == 0 ? half.x : row == 1 ? half.y : half.z) = v;
    }
    return {c - half, c + half};
}

Plane Plane::fromPointNormal(Vec3 point, Vec3 normal) {
    const Vec3 n = normalize(normal);
    return {n, -dot(n, point)};
}

std::optional<float> intersect(const Ray& ray, const Plane& plane) {
    const float denom = dot(plane.normal, ray.direction);
    if (std::abs(denom) < 1e-8f) {
        return std::nullopt;
    }
    const float t = -plane.distanceTo(ray.origin) / denom;
    if (t < 0.0f) {
        return std::nullopt;
    }
    return t;
}

std::optional<float> intersect(const Ray& ray, const Aabb& box) {
    float tMin = 0.0f;
    float tMax = 1e30f;
    const float origin[3] = {ray.origin.x, ray.origin.y, ray.origin.z};
    const float dir[3] = {ray.direction.x, ray.direction.y, ray.direction.z};
    const float lo[3] = {box.min.x, box.min.y, box.min.z};
    const float hi[3] = {box.max.x, box.max.y, box.max.z};
    for (int i = 0; i < 3; ++i) {
        if (std::abs(dir[i]) < 1e-12f) {
            if (origin[i] < lo[i] || origin[i] > hi[i]) {
                return std::nullopt;
            }
            continue;
        }
        float t0 = (lo[i] - origin[i]) / dir[i];
        float t1 = (hi[i] - origin[i]) / dir[i];
        if (t0 > t1) {
            std::swap(t0, t1);
        }
        tMin = std::max(tMin, t0);
        tMax = std::min(tMax, t1);
        if (tMin > tMax) {
            return std::nullopt;
        }
    }
    return tMin;
}

Frustum Frustum::fromMatrix(const Mat4& vp) {
    auto row = [&](int r) { return Vec4{vp.at(r, 0), vp.at(r, 1), vp.at(r, 2), vp.at(r, 3)}; };
    const Vec4 r0 = row(0);
    const Vec4 r1 = row(1);
    const Vec4 r2 = row(2);
    const Vec4 r3 = row(3);
    auto make = [](Vec4 v) {
        const Vec3 n{v.x, v.y, v.z};
        const float len = length(n);
        return Plane{n / len, v.w / len};
    };
    auto add = [](Vec4 a, Vec4 b) { return Vec4{a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w}; };
    auto sub = [](Vec4 a, Vec4 b) { return Vec4{a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w}; };
    Frustum f;
    f.planes[0] = make(add(r3, r0)); // left
    f.planes[1] = make(sub(r3, r0)); // right
    f.planes[2] = make(add(r3, r1)); // bottom
    f.planes[3] = make(sub(r3, r1)); // top
    f.planes[4] = make(r2);          // near (depth 0)
    f.planes[5] = make(sub(r3, r2)); // far (depth 1)
    return f;
}

bool Frustum::intersects(const Aabb& box) const {
    if (box.empty()) {
        return false;
    }
    for (const Plane& p : planes) {
        // The box corner furthest along the plane normal.
        const Vec3 corner{p.normal.x >= 0.0f ? box.max.x : box.min.x,
                          p.normal.y >= 0.0f ? box.max.y : box.min.y,
                          p.normal.z >= 0.0f ? box.max.z : box.min.z};
        if (p.distanceTo(corner) < 0.0f) {
            return false;
        }
    }
    return true;
}

Ray screenRay(const Mat4& inverseViewProjection, Vec2 screen, Vec2 viewport) {
    const float ndcX = (screen.x / viewport.x) * 2.0f - 1.0f;
    const float ndcY = 1.0f - (screen.y / viewport.y) * 2.0f;
    const Vec3 nearPoint = transformPoint(inverseViewProjection, {ndcX, ndcY, 0.0f});
    const Vec3 farPoint = transformPoint(inverseViewProjection, {ndcX, ndcY, 1.0f});
    return {nearPoint, normalize(farPoint - nearPoint)};
}

std::optional<Vec2> worldToScreen(const Mat4& viewProjection, Vec3 world, Vec2 viewport) {
    const Vec4 clip = viewProjection * Vec4{world.x, world.y, world.z, 1.0f};
    if (clip.w <= 1e-6f) {
        return std::nullopt;
    }
    const float ndcX = clip.x / clip.w;
    const float ndcY = clip.y / clip.w;
    return Vec2{(ndcX + 1.0f) * 0.5f * viewport.x, (1.0f - ndcY) * 0.5f * viewport.y};
}

} // namespace splitter

namespace splitter {

void decompose(const Mat4& m, Vec3& position, Quat& rotation, Vec3& scale) {
    position = {m.at(0, 3), m.at(1, 3), m.at(2, 3)};
    scale = {length(Vec3{m.at(0, 0), m.at(1, 0), m.at(2, 0)}),
             length(Vec3{m.at(0, 1), m.at(1, 1), m.at(2, 1)}),
             length(Vec3{m.at(0, 2), m.at(1, 2), m.at(2, 2)})};
    rotation = Quat::fromMatrix(m);
}

} // namespace splitter
