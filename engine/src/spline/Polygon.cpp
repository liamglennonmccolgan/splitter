#include "splitter/spline/Polygon.hpp"

#include <algorithm>
#include <cstddef>

namespace splitter {

namespace {

float cross(Vec2 a, Vec2 b, Vec2 c) {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

bool inside(Vec2 p, Vec2 a, Vec2 b, Vec2 c) {
    return cross(a, b, p) >= 0.0f && cross(b, c, p) >= 0.0f && cross(c, a, p) >= 0.0f;
}

} // namespace

float signedArea(std::span<const Vec2> outline) {
    float twice = 0.0f;
    for (std::size_t i = 0; i < outline.size(); ++i) {
        const Vec2 a = outline[i];
        const Vec2 b = outline[(i + 1) % outline.size()];
        twice += a.x * b.y - b.x * a.y;
    }
    return twice * 0.5f;
}

std::vector<std::uint32_t> triangulate(std::span<const Vec2> outline) {
    std::vector<std::uint32_t> triangles;
    std::vector<std::uint32_t> left(outline.size());
    for (std::size_t i = 0; i < left.size(); ++i) {
        left[i] = static_cast<std::uint32_t>(i);
    }
    if (signedArea(outline) < 0.0f) {
        std::reverse(left.begin(), left.end());
    }
    // Ear clipping: cut off corners that contain no other point.
    std::size_t i = 0;
    std::size_t misses = 0;
    while (left.size() >= 3) {
        const std::size_t n = left.size();
        i %= n;
        const std::uint32_t ia = left[(i + n - 1) % n];
        const std::uint32_t ib = left[i];
        const std::uint32_t ic = left[(i + 1) % n];
        const Vec2 a = outline[ia];
        const Vec2 b = outline[ib];
        const Vec2 c = outline[ic];
        const float turn = cross(a, b, c);
        bool ear = turn >= 0.0f;
        for (std::size_t k = 0; ear && turn > 0.0f && k < n; ++k) {
            const Vec2 p = outline[left[k]];
            // Points that share a corner's place (a path touching itself) do not count.
            ear = left[k] == ia || left[k] == ib || left[k] == ic || p == a || p == b || p == c ||
                  !inside(p, a, b, c);
        }
        if (!ear && misses < n) {
            ++misses;
            ++i;
            continue;
        }
        // Give up on finding a clean ear after a full round (the outline
        // crosses itself): cut this one, so the loop always ends.
        if (turn > 0.0f) {
            triangles.insert(triangles.end(), {ia, ib, ic});
        }
        left.erase(left.begin() + static_cast<std::ptrdiff_t>(i));
        misses = 0;
        i = i == 0 ? 0 : i - 1;
    }
    return triangles;
}

} // namespace splitter
