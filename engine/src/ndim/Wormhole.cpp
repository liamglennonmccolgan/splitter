#include "splitter/ndim/Wormhole.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace splitter::ndim {

namespace {

Quat rotationOf(const Mat4& m) {
    return normalize(Quat::fromMatrix(m));
}

WormholeMouth makeMouth(std::uint32_t cell, const Mat4& pose, const std::vector<Vec2>& shape) {
    WormholeMouth m;
    m.cell = cell;
    m.pose = pose;
    m.center = transformPoint(pose, Vec3{});
    m.normal = normalize(transformDirection(pose, Vec3{0.0f, 0.0f, 1.0f}));
    m.outline.reserve(shape.size());
    for (Vec2 p : shape) {
        m.outline.push_back(transformPoint(pose, Vec3{p.x, p.y, 0.0f}));
    }
    return m;
}

} // namespace

std::vector<Vec2> wormholeWindow(float width, float height, int sides) {
    sides = std::clamp(sides, 3, 8);
    const float n = static_cast<float>(sides);
    // Symmetric about the local y axis, so the window matches itself when the
    // far mouth turns it around: a corner on top for an odd count, a flat top
    // for an even one (four sides make a rectangle).
    const float start = 0.5f * kPi + (sides % 2 == 0 ? kPi / n : 0.0f);
    std::vector<Vec2> corners;
    Vec2 low{std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
    Vec2 high{-low.x, -low.y};
    for (int i = 0; i < sides; ++i) {
        const float a = start + 2.0f * kPi * static_cast<float>(i) / n;
        const Vec2 p{std::cos(a), std::sin(a)};
        corners.push_back(p);
        low = {std::min(low.x, p.x), std::min(low.y, p.y)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y)};
    }
    // Stretch to the size asked for, centered on the origin.
    const Vec2 mid{0.5f * (low.x + high.x), 0.5f * (low.y + high.y)};
    const float sx = std::max(width, 1e-3f) / std::max(high.x - low.x, 1e-6f);
    const float sy = std::max(height, 1e-3f) / std::max(high.y - low.y, 1e-6f);
    for (Vec2& p : corners) {
        p = {(p.x - mid.x) * sx, (p.y - mid.y) * sy};
    }
    return corners;
}

Wormhole makeWormhole(std::uint32_t cellA, const Mat4& poseA, std::uint32_t cellB,
                      const Mat4& poseB, std::vector<Vec2> shape) {
    Wormhole w;
    w.mouths[0] = makeMouth(cellA, poseA, shape);
    w.mouths[1] = makeMouth(cellB, poseB, shape);
    // Half a turn about the window's up axis: what goes into one mouth comes
    // out of the other facing away from it.
    const Mat4 turn = Mat4::rotation(Quat::axisAngle(kUp, kPi));
    w.through[0] = poseB * turn * inverse(poseA);
    w.through[1] = poseA * turn * inverse(poseB);
    w.shape = std::move(shape);
    return w;
}

std::optional<float> crossesMouth(const WormholeMouth& mouth, Vec3 from, Vec3 to) {
    if (mouth.outline.size() < 3) {
        return std::nullopt;
    }
    const float df = dot(mouth.normal, from - mouth.center);
    const float dt = dot(mouth.normal, to - mouth.center);
    const bool crosses = (df > 0.0f && dt <= 0.0f) || (df < 0.0f && dt >= 0.0f);
    if (!crosses) {
        return std::nullopt;
    }
    const float t = df / (df - dt);
    const Vec3 hit = from + (to - from) * t;
    // Inside the window: on the inner side of every edge (corners run
    // counterclockwise seen from the front), give or take kMouthEdgeSlack,
    // so feet on the floor at a doorway's sill still go through.
    for (std::size_t i = 0; i < mouth.outline.size(); ++i) {
        const Vec3 a = mouth.outline[i];
        const Vec3 b = mouth.outline[(i + 1) % mouth.outline.size()];
        const float edge = length(b - a);
        if (edge > 0.0f && dot(cross(b - a, hit - a), mouth.normal) < -kMouthEdgeSlack * edge) {
            return std::nullopt;
        }
    }
    return t;
}

namespace {

/// moveThrough with an optional space: without one there is a single
/// boundless cell 0 (an ordinary 3D world) and only mouths are crossed.
HyperLocation travel(const HyperSpace* space, std::span<const Wormhole> wormholes,
                     std::uint32_t cell, Vec3 from, Vec3 to, Quat rotation) {
    HyperLocation loc;
    loc.cell = cell;
    loc.position = to;
    loc.rotation = rotation;
    if (space != nullptr ? cell >= space->cellCount() : cell != 0) {
        return loc;
    }
    // The mouth just come out of, which the rest of the segment starts on.
    std::size_t skipHole = wormholes.size();
    std::size_t skipEnd = 0;
    static const HyperCell kBoundless;
    for (int step = 0; step < 16; ++step) {
        const HyperCell& c = space != nullptr ? space->cell(loc.cell) : kBoundless;
        const float eps = 1e-5f * std::max(c.inradius, 1e-3f);
        const Vec3 along = loc.position - from;

        // The first mouth in this cell the segment passes through.
        float mouthT = std::numeric_limits<float>::max();
        std::size_t hole = wormholes.size();
        std::size_t end = 0;
        for (std::size_t w = 0; w < wormholes.size(); ++w) {
            for (std::size_t e = 0; e < 2; ++e) {
                const WormholeMouth& m = wormholes[w].mouths[e];
                if (m.cell != loc.cell || (w == skipHole && e == skipEnd)) {
                    continue;
                }
                if (const auto t = crossesMouth(m, from, loc.position); t && *t < mouthT) {
                    mouthT = *t;
                    hole = w;
                    end = e;
                }
            }
        }

        // The first face the segment leaves the cell through (as HyperSpace::move).
        const CellPortal* face = nullptr;
        float faceT = std::numeric_limits<float>::max();
        for (const CellPortal& p : c.portals) {
            const float past = dot(p.normal, loc.position) - p.distance;
            const float rate = dot(p.normal, along);
            if (past <= eps || rate <= 0.0f) {
                continue;
            }
            const float t = (p.distance - dot(p.normal, from)) / rate;
            if (t < faceT) {
                faceT = t;
                face = &p;
            }
        }
        if (hole < wormholes.size() && (face == nullptr || mouthT <= faceT)) {
            const Mat4& through = wormholes[hole].through[end];
            from = transformPoint(through, from + along * mouthT);
            loc.position = transformPoint(through, loc.position);
            loc.rotation = normalize(rotationOf(through) * loc.rotation);
            loc.jump = through * loc.jump;
            loc.cell = wormholes[hole].mouths[1 - end].cell;
            ++loc.crossings;
            skipHole = hole;
            skipEnd = 1 - end;
            continue;
        }
        if (face == nullptr) {
            // Outside a face the segment doesn't head through: leave by the
            // face it is furthest past.
            float worst = eps;
            for (const CellPortal& p : c.portals) {
                const float past = dot(p.normal, loc.position) - p.distance;
                if (past > worst) {
                    worst = past;
                    face = &p;
                }
            }
            if (face == nullptr) {
                break;
            }
            faceT = 1.0f;
        }
        from = transformPoint(face->toNeighbor, from + along * std::clamp(faceT, 0.0f, 1.0f));
        loc.position = transformPoint(face->toNeighbor, loc.position);
        loc.rotation = normalize(rotationOf(face->toNeighbor) * loc.rotation);
        loc.jump = face->toNeighbor * loc.jump;
        loc.cell = face->neighbor;
        ++loc.crossings;
        skipHole = wormholes.size();
    }
    return loc;
}

} // namespace

HyperLocation moveThrough(const HyperSpace& space, std::span<const Wormhole> wormholes,
                          std::uint32_t cell, Vec3 from, Vec3 to, Quat rotation) {
    return travel(&space, wormholes, cell, from, to, rotation);
}

HyperLocation moveThrough(std::span<const Wormhole> wormholes, Vec3 from, Vec3 to, Quat rotation) {
    return travel(nullptr, wormholes, 0, from, to, rotation);
}

namespace {

/// A cubic Bezier curve from p0 out along n0, and back in along n1 to p3.
std::vector<VecN> throatCurve(const VecN& p0, const VecN& n0, const VecN& p3, const VecN& n1,
                              double reach, std::size_t samples) {
    std::vector<VecN> points;
    samples = std::max<std::size_t>(samples, 2);
    const VecN p1 = p0 + n0 * reach;
    const VecN p2 = p3 + n1 * reach;
    points.reserve(samples);
    for (std::size_t i = 0; i < samples; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(samples - 1);
        const double u = 1.0 - t;
        points.push_back(p0 * (u * u * u) + p1 * (3.0 * u * u * t) + p2 * (3.0 * u * t * t) +
                         p3 * (t * t * t));
    }
    return points;
}

VecN lift(Vec3 p) {
    return VecN(std::vector<double>{p.x, p.y, p.z, 0.0});
}

} // namespace

std::vector<VecN> wormholeThroat(const HyperSpace& space, const Wormhole& wormhole,
                                 std::size_t samples) {
    const WormholeMouth& a = wormhole.mouths[0];
    const WormholeMouth& b = wormhole.mouths[1];
    if (a.cell >= space.cellCount() || b.cell >= space.cellCount()) {
        return {};
    }
    const VecN p0 = space.toGlobal(a.cell, a.center);
    const VecN p3 = space.toGlobal(b.cell, b.center);
    // Out along each cell's outward normal, far enough to clear the cells
    // between the mouths, and back in.
    const double reach = 0.5 * length(p3 - p0) +
                         0.25 * static_cast<double>(std::max(space.cell(a.cell).circumradius,
                                                             space.cell(b.cell).circumradius));
    return throatCurve(p0, space.cell(a.cell).normal, p3, space.cell(b.cell).normal, reach,
                       samples);
}

std::vector<VecN> wormholeThroat(const Wormhole& wormhole, std::size_t samples) {
    // The world is the hyperplane w = 0; it folds along +w, so the throat
    // arcs out to w > 0 between the mouths.
    const VecN p0 = lift(wormhole.mouths[0].center);
    const VecN p3 = lift(wormhole.mouths[1].center);
    const VecN w = VecN::axis(4, 3);
    return throatCurve(p0, w, p3, w, 0.5 * length(p3 - p0) + 1.0, samples);
}

} // namespace splitter::ndim
