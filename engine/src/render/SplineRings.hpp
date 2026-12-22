#pragma once
// Shared by the geometry built along splines in 3D (SplineMesh.cpp) and in 2D
// (SplineShape2D.cpp).

#include "splitter/ecs/World.hpp"
#include "splitter/spline/Spline.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace splitter::detail {

/// A cross-section's place on the path. At a sharp corner, `other` is the
/// direction on the far side, so both sides can meet in a miter.
struct Ring {
    SplineSample sample;
    Vec3 other;
};

/// Cross-sections along a path, close enough together that it turns less than
/// `maxAngle` radians from one to the next.
std::vector<Ring> ringsAlong(const SplineCurve& curve, float maxAngle);

/// Slides a point of a cross-section along the path onto the plane half way
/// between the directions before and after a corner.
Vec3 miter(Vec3 offset, const Ring& ring);

/// FNV-1a over plain values.
class Hash {
public:
    void add(const std::string& s) {
        bytes(s.data(), s.size());
        add(static_cast<float>(s.size()));
    }
    void add(float v) { bytes(&v, sizeof(v)); }
    void add(bool v) { add(v ? 1.0f : 0.0f); }
    void add(Vec2 v) {
        add(v.x);
        add(v.y);
    }
    void add(Vec3 v) {
        add(v.x);
        add(v.y);
        add(v.z);
    }
    template <typename T> void add(const std::vector<T>& list) {
        add(static_cast<float>(list.size()));
        for (const T& item : list) {
            add(item);
        }
    }
    [[nodiscard]] std::uint64_t value() const { return m_hash == 0 ? 1 : m_hash; }

private:
    void bytes(const void* data, std::size_t size) {
        const auto* p = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0; i < size; ++i) {
            m_hash = (m_hash ^ p[i]) * 1099511628211ull;
        }
    }
    std::uint64_t m_hash = 14695981039346656037ull;
};

/// Adds a spline and where it lies, seen from `user`.
void addSpline(Hash& h, World& world, Entity user, Entity owner, const Spline& spline);

} // namespace splitter::detail
