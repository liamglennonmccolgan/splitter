#include "splitter/spline/Spline.hpp"

#include "splitter/ecs/Hierarchy.hpp"
#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"

#include <algorithm>
#include <cmath>

namespace splitter {

void registerSplineComponents(ComponentRegistry& registry) {
    registry.add<Spline>("Spline")
        .field("points", &Spline::points)
        .field("closed", &Spline::closed)
        .field("mode", &Spline::mode)
        .field("modes", &Spline::modes)
        .field("handlesIn", &Spline::handlesIn)
        .field("handlesOut", &Spline::handlesOut)
        .angles("rolls", &Spline::rolls)
        .field("widths", &Spline::widths)
        .field("frame", &Spline::frame);
    registry.add<SplineFollower>("SplineFollower")
        .field("spline", &SplineFollower::spline)
        .field("speed", &SplineFollower::speed)
        .field("distance", &SplineFollower::distance)
        .field("mode", &SplineFollower::mode)
        .field("playing", &SplineFollower::playing)
        .field("reverse", &SplineFollower::reverse)
        .field("orient", &SplineFollower::orient)
        .field("offset", &SplineFollower::offset);
}

namespace spline {

namespace {

constexpr float kTiny = 1e-6f;

template <typename T> T valueAt(const std::vector<T>& list, std::size_t index, T fallback) {
    return index < list.size() ? list[index] : fallback;
}

/// Sets an entry, padding with `fallback`, and drops trailing defaults so
/// scene files stay short.
template <typename T>
void setValue(std::vector<T>& list, std::size_t index, T value, const T& fallback) {
    if (index >= list.size()) {
        if (value == fallback) {
            return;
        }
        list.resize(index + 1, fallback);
    }
    list[index] = std::move(value);
    while (!list.empty() && list.back() == fallback) {
        list.pop_back();
    }
}

template <typename T>
void insertValue(std::vector<T>& list, std::size_t index, T value, const T& fallback) {
    if (index < list.size()) {
        list.insert(list.begin() + static_cast<std::ptrdiff_t>(index), std::move(value));
    } else {
        setValue(list, index, std::move(value), fallback);
    }
}

template <typename T> void eraseValue(std::vector<T>& list, std::size_t index) {
    if (index < list.size()) {
        list.erase(list.begin() + static_cast<std::ptrdiff_t>(index));
    }
}

template <typename T>
void reverseValues(std::vector<T>& list, std::size_t count, const T& fallback) {
    if (list.empty()) {
        return;
    }
    list.resize(count, fallback);
    std::reverse(list.begin(), list.end());
    while (!list.empty() && list.back() == fallback) {
        list.pop_back();
    }
}

const char* modeName(PointMode mode) {
    switch (mode) {
    case PointMode::Corner:
        return "corner";
    case PointMode::Bezier:
        return "bezier";
    case PointMode::Smooth:
        break;
    }
    return "smooth";
}

PointMode parseMode(std::string_view name) {
    return name == "corner"   ? PointMode::Corner
           : name == "bezier" ? PointMode::Bezier
                              : PointMode::Smooth;
}

/// The point before and after, or nullopt at an open end.
std::optional<std::size_t> neighbor(const Spline& s, std::size_t index, bool next) {
    const std::size_t n = s.points.size();
    if (n < 2) {
        return std::nullopt;
    }
    if (next) {
        return index + 1 < n ? std::optional(index + 1)
                             : (s.closed ? std::optional<std::size_t>(0) : std::nullopt);
    }
    return index > 0 ? std::optional(index - 1) : (s.closed ? std::optional(n - 1) : std::nullopt);
}

/// Handles of a smooth point with neighbors on both sides: the tangent of a
/// centripetal Catmull-Rom curve, which never overshoots or loops between
/// points placed at uneven distances.
Handles smoothHandles(Vec3 before, Vec3 point, Vec3 after) {
    const float a = distance(before, point); // the square of the centripetal step
    const float b = distance(point, after);
    if (a < kTiny || b < kTiny) {
        return {};
    }
    const float da = std::sqrt(a);
    const float db = std::sqrt(b);
    const Vec3 v = ((after - point) * a + (point - before) * b) / (3.0f * (da + db));
    return {v * (-1.0f / db), v * (1.0f / da)};
}

Vec3 bezier(Vec3 a, Vec3 b, Vec3 c, Vec3 d, float t) {
    const Vec3 ab = lerp(a, b, t);
    const Vec3 bc = lerp(b, c, t);
    const Vec3 cd = lerp(c, d, t);
    return lerp(lerp(ab, bc, t), lerp(bc, cd, t), t);
}

} // namespace

PointMode pointMode(const Spline& s, std::size_t index) {
    const std::string& own = index < s.modes.size() ? s.modes[index] : s.mode;
    return parseMode(own.empty() ? s.mode : own);
}

void setPointMode(Spline& s, std::size_t index, PointMode mode) {
    if (index >= s.points.size()) {
        return;
    }
    const Handles current = handles(s, index);
    setValue(s.modes, index,
             parseMode(s.mode) == mode ? std::string() : std::string(modeName(mode)),
             std::string());
    setHandles(s, index, mode == PointMode::Bezier ? current : Handles{});
}

Handles handles(const Spline& s, std::size_t index) {
    if (index >= s.points.size()) {
        return {};
    }
    const PointMode mode = pointMode(s, index);
    if (mode == PointMode::Bezier) {
        return {valueAt(s.handlesIn, index, Vec3{}), valueAt(s.handlesOut, index, Vec3{})};
    }
    const Vec3 p = s.points[index];
    const auto before = neighbor(s, index, false);
    const auto after = neighbor(s, index, true);
    if (mode == PointMode::Smooth && before && after) {
        return smoothHandles(s.points[*before], p, s.points[*after]);
    }
    // Corners and open ends aim at the neighbor's own handle (a third of the
    // way), so the path leaves in a straight line or bends into a curve.
    const auto toward = [&](std::optional<std::size_t> other, bool next) -> Vec3 {
        if (!other) {
            return {};
        }
        const Vec3 target = s.points[*other];
        const auto beyond = neighbor(s, *other, next);
        if (mode == PointMode::Smooth) {
            const PointMode theirs = pointMode(s, *other);
            std::optional<Vec3> handle;
            if (theirs == PointMode::Bezier) {
                handle = valueAt(next ? s.handlesIn : s.handlesOut, *other, Vec3{});
            } else if (theirs == PointMode::Smooth && beyond) {
                handle = next ? smoothHandles(p, target, s.points[*beyond]).in
                              : smoothHandles(s.points[*beyond], target, p).out;
            }
            if (handle) {
                return (target + *handle - p) * 0.5f; // the end of a parabola
            }
        }
        return (target - p) / 3.0f;
    };
    return {toward(before, false), toward(after, true)};
}

void setHandles(Spline& s, std::size_t index, Handles h) {
    setValue(s.handlesIn, index, h.in, Vec3{});
    setValue(s.handlesOut, index, h.out, Vec3{});
}

float roll(const Spline& s, std::size_t index) {
    return valueAt(s.rolls, index, 0.0f);
}

void setRoll(Spline& s, std::size_t index, float radians) {
    setValue(s.rolls, index, radians, 0.0f);
}

float width(const Spline& s, std::size_t index) {
    return valueAt(s.widths, index, 1.0f);
}

void setWidth(Spline& s, std::size_t index, float value) {
    setValue(s.widths, index, value, 1.0f);
}

void insertPoint(Spline& s, std::size_t index, Vec3 position) {
    index = std::min(index, s.points.size());
    s.points.insert(s.points.begin() + static_cast<std::ptrdiff_t>(index), position);
    insertValue(s.modes, index, std::string(), std::string());
    insertValue(s.handlesIn, index, Vec3{}, Vec3{});
    insertValue(s.handlesOut, index, Vec3{}, Vec3{});
    insertValue(s.rolls, index, 0.0f, 0.0f);
    insertValue(s.widths, index, 1.0f, 1.0f);
}

std::size_t splitAt(Spline& s, float parameter) {
    const std::size_t n = s.points.size();
    if (n < 2) {
        insertPoint(s, n, n == 0 ? Vec3{} : s.points.back());
        return n;
    }
    const std::size_t segments = s.closed ? n : n - 1;
    const float p = clamp(parameter, 0.0f, static_cast<float>(segments));
    const std::size_t a = std::min(static_cast<std::size_t>(p), segments - 1);
    const std::size_t b = (a + 1) % n;
    const float t = p - static_cast<float>(a);

    const Handles ha = handles(s, a);
    const Handles hb = handles(s, b);
    const PointMode modeA = pointMode(s, a);
    const PointMode modeB = pointMode(s, b);
    const Vec3 p0 = s.points[a];
    const Vec3 p3 = s.points[b];
    const Vec3 p1 = p0 + ha.out;
    const Vec3 p2 = p3 + hb.in;
    const Vec3 at = bezier(p0, p1, p2, p3, t);
    const float newRoll = lerp(roll(s, a), roll(s, b), t);
    const float newWidth = lerp(width(s, a), width(s, b), t);

    const std::size_t index = a + 1;
    insertPoint(s, index, at);
    setRoll(s, index, newRoll);
    setWidth(s, index, newWidth);
    if (modeA == PointMode::Corner && modeB == PointMode::Corner) {
        setPointMode(s, index, PointMode::Corner);
    } else if (modeA == PointMode::Bezier || modeB == PointMode::Bezier) {
        // De Casteljau: both halves together trace the old curve. A neighbor
        // that worked out its own handles has to keep the ones it had.
        const Vec3 mid = lerp(p1, p2, t);
        const Vec3 q1 = lerp(p0, p1, t);
        const Vec3 r2 = lerp(p2, p3, t);
        const std::size_t after = (index + 1) % s.points.size();
        for (const std::size_t i : {a, index, after}) {
            if (pointMode(s, i) != PointMode::Bezier) {
                setPointMode(s, i, PointMode::Bezier);
            }
        }
        setHandles(s, index, {lerp(q1, mid, t) - at, lerp(mid, r2, t) - at});
        setHandles(s, a, {ha.in, q1 - p0});
        setHandles(s, after, {r2 - p3, hb.out});
    } else {
        setPointMode(s, index, PointMode::Smooth);
    }
    return index;
}

void removePoint(Spline& s, std::size_t index) {
    eraseValue(s.points, index);
    eraseValue(s.modes, index);
    eraseValue(s.handlesIn, index);
    eraseValue(s.handlesOut, index);
    eraseValue(s.rolls, index);
    eraseValue(s.widths, index);
}

void reverse(Spline& s) {
    const std::size_t n = s.points.size();
    std::reverse(s.points.begin(), s.points.end());
    reverseValues(s.modes, n, std::string());
    reverseValues(s.handlesIn, n, Vec3{});
    reverseValues(s.handlesOut, n, Vec3{});
    std::swap(s.handlesIn, s.handlesOut);
    reverseValues(s.rolls, n, 0.0f);
    for (float& r : s.rolls) {
        r = r == 0.0f ? 0.0f : -r; // leaning right is leaning left on the way back
    }
    reverseValues(s.widths, n, 1.0f);
}

} // namespace spline

// --- Finding splines -------------------------------------------------------------------

Entity findSpline(World& world, Entity user, std::string_view name) {
    if (name.empty()) {
        for (Entity e = user; e.valid(); e = world.parentOf(e)) {
            if (world.has<Spline>(e)) {
                return e;
            }
        }
        return kNullEntity;
    }
    const auto matches = [&](Entity e) { return world.nameOf(e) == name && world.has<Spline>(e); };
    for (const Entity e : world.childrenOf(user)) {
        if (matches(e)) {
            return e;
        }
    }
    if (const Entity parent = world.parentOf(user); parent.valid()) {
        if (matches(parent)) {
            return parent;
        }
        for (const Entity e : world.childrenOf(parent)) {
            if (matches(e)) {
                return e;
            }
        }
    }
    if (const Entity first = world.findByName(name); !first.valid() || world.has<Spline>(first)) {
        return first;
    }
    // Something else has the name too: look at the splines themselves.
    Entity found = kNullEntity;
    world.each<Spline>([&](Entity e, Spline&) {
        if (!found.valid() && world.nameOf(e) == name) {
            found = e;
        }
    });
    return found;
}

std::optional<SplineCurve> localSplineCurve(World& world, Entity user, std::string_view name) {
    const Entity owner = findSpline(world, user, name);
    const Spline* s = world.get<Spline>(owner);
    if (s == nullptr || s->points.empty()) {
        return std::nullopt;
    }
    if (owner == user) {
        return SplineCurve(*s);
    }
    return SplineCurve(*s, inverse(worldTransform3D(world, user).matrix()) *
                               worldTransform3D(world, owner).matrix());
}

} // namespace splitter
