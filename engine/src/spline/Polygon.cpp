#include "splitter/spline/Polygon.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <utility>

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

std::vector<std::vector<std::uint32_t>> convexParts(std::span<const Vec2> points,
                                                    std::span<const std::uint32_t> triangles,
                                                    std::size_t maxCorners) {
    std::map<std::pair<long, long>, std::uint32_t> places;
    std::vector<std::uint32_t> first(points.size());
    for (std::size_t i = 0; i < points.size(); ++i) {
        const std::pair key{std::lround(points[i].x * 1e4f), std::lround(points[i].y * 1e4f)};
        first[i] = places.try_emplace(key, static_cast<std::uint32_t>(i)).first->second;
    }
    std::vector<std::vector<std::uint32_t>> parts;
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::size_t> sideOf; // directed side -> part
    for (std::size_t i = 0; i + 2 < triangles.size(); i += 3) {
        const std::uint32_t a = first[triangles[i]];
        const std::uint32_t b = first[triangles[i + 1]];
        const std::uint32_t c = first[triangles[i + 2]];
        if (a == b || b == c || c == a || cross(points[a], points[b], points[c]) <= 0.0f) {
            continue;
        }
        for (const auto& side : {std::pair{a, b}, std::pair{b, c}, std::pair{c, a}}) {
            sideOf[side] = parts.size();
        }
        parts.push_back({a, b, c});
    }
    const auto sides = sideOf; // the loop changes who owns them
    for (const auto& [side, ignored] : sides) {
        const auto one = sideOf.find(side);
        const auto two = sideOf.find({side.second, side.first});
        if (side.first > side.second || one == sideOf.end() || two == sideOf.end() ||
            one->second == two->second) {
            continue;
        }
        std::vector<std::uint32_t> p = parts[one->second];
        std::vector<std::uint32_t> q = parts[two->second];
        if (p.size() + q.size() - 2 > maxCorners) {
            continue;
        }
        // p from the side's end around to its start, then q's other corners.
        std::rotate(p.begin(), std::find(p.begin(), p.end(), side.second), p.end());
        std::rotate(q.begin(), std::find(q.begin(), q.end(), side.first), q.end());
        std::vector<std::uint32_t> joined = p;
        joined.insert(joined.end(), q.begin() + 1, q.end() - 1);
        const std::size_t n = joined.size();
        bool convex = true;
        for (std::size_t i = 0; convex && i < n; ++i) {
            const Vec2 a = points[joined[i]];
            const Vec2 b = points[joined[(i + 1) % n]];
            const Vec2 c = points[joined[(i + 2) % n]];
            convex = cross(a, b, c) >= -1e-6f &&
                     std::count(joined.begin(), joined.end(), joined[i]) == 1;
        }
        if (!convex) {
            continue;
        }
        const std::size_t into = one->second;
        const std::size_t from = two->second;
        sideOf.erase(one);
        sideOf.erase(std::pair{side.second, side.first});
        for (std::size_t i = 0; i < q.size(); ++i) {
            if (const auto moved = sideOf.find({q[i], q[(i + 1) % q.size()]});
                moved != sideOf.end() && moved->second == from) {
                moved->second = into;
            }
        }
        parts[into] = std::move(joined);
        parts[from].clear();
    }
    std::erase_if(parts, [](const auto& part) { return part.empty(); });
    return parts;
}

} // namespace splitter
