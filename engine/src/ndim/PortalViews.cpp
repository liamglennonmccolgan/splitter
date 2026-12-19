#include "splitter/ndim/PortalViews.hpp"

#include <algorithm>
#include <cmath>
#include <deque>

namespace splitter::ndim {

std::vector<Vec3> clipPolygon(const std::vector<Vec3>& polygon, const Plane& plane) {
    std::vector<Vec3> out;
    for (std::size_t i = 0; i < polygon.size(); ++i) {
        const Vec3 a = polygon[i];
        const Vec3 b = polygon[(i + 1) % polygon.size()];
        const float da = plane.distanceTo(a);
        const float db = plane.distanceTo(b);
        if (da >= 0.0f) {
            out.push_back(a);
        }
        if ((da >= 0.0f) != (db >= 0.0f)) {
            out.push_back(a + (b - a) * (da / (da - db)));
        }
    }
    return out;
}

namespace {

/// Planes from the eye through each edge of a window, facing into it.
std::vector<Plane> windowPlanes(const std::vector<Vec3>& window, Vec3 eye, std::size_t maxEdges) {
    Vec3 center;
    for (Vec3 p : window) {
        center += p;
    }
    center = center / static_cast<float>(window.size());
    struct Edge {
        Plane plane;
        float length = 0.0f;
    };
    std::vector<Edge> edges;
    for (std::size_t i = 0; i < window.size(); ++i) {
        const Vec3 a = window[i];
        const Vec3 b = window[(i + 1) % window.size()];
        Vec3 n = cross(a - eye, b - eye);
        const float len = length(n);
        // An edge that subtends (almost) no angle, such as two copies of a
        // corner left by clipping, has no reliable direction: skip it.
        if (len <= 1e-5f * length(a - eye) * length(b - eye)) {
            continue;
        }
        n = n / len;
        if (dot(n, center - eye) < 0.0f) {
            n = -n;
        }
        edges.push_back({Plane{n, -dot(n, eye)}, distance(a, b)});
    }
    if (edges.size() > maxEdges) {
        // Short edges come from clipping slivers; the long ones shape the window.
        std::stable_sort(edges.begin(), edges.end(),
                         [](const Edge& x, const Edge& y) { return x.length > y.length; });
        edges.resize(maxEdges);
    }
    std::vector<Plane> planes;
    planes.reserve(edges.size() + 1);
    for (const Edge& e : edges) {
        planes.push_back(e.plane);
    }
    return planes;
}

/// About how big a convex window looks from the eye: the area of its
/// corners' directions on the unit sphere, as a fan of flat triangles.
double solidAngle(const std::vector<Vec3>& window, Vec3 eye) {
    if (window.size() < 3) {
        return 0.0;
    }
    std::vector<Vec3> dirs;
    dirs.reserve(window.size());
    for (Vec3 p : window) {
        const float len = length(p - eye);
        if (len <= 1e-6f) {
            return 4.0 * 3.14159265358979; // the eye is on the window
        }
        dirs.push_back((p - eye) / len);
    }
    double area = 0.0;
    for (std::size_t i = 1; i + 1 < dirs.size(); ++i) {
        area += 0.5 * static_cast<double>(length(cross(dirs[i] - dirs[0], dirs[i + 1] - dirs[0])));
    }
    return area;
}

} // namespace

namespace {

/// portalViews with an optional space: without one there is a single
/// boundless cell 0 with no faces, and only wormhole mouths are windows.
std::vector<PortalView> viewsFrom(const HyperSpace* space, std::uint32_t eyeCell,
                                  const Mat4& eyeCellToWorld, Vec3 eye,
                                  const std::array<Plane, 6>& frustum,
                                  const PortalViewOptions& options,
                                  std::span<const Wormhole> wormholes) {
    std::vector<PortalView> views;
    if ((space != nullptr ? eyeCell >= space->cellCount() : eyeCell != 0) ||
        options.maxViews == 0) {
        return views;
    }
    views.push_back({eyeCell, eyeCellToWorld, {}, 0, -1});
    const std::size_t maxEdges = options.maxPlanes > 1 ? options.maxPlanes - 1 : 1;
    const std::size_t maxMouthEdges =
        std::min(maxEdges, options.maxMouthPlanes > 1 ? options.maxMouthPlanes - 1 : 1);

    // The part of a window (in world space) seen from view `here`, or empty.
    auto visible = [&](const PortalView& here, const std::vector<Vec3>& outline) {
        std::vector<Vec3> window;
        window.reserve(outline.size());
        for (Vec3 p : outline) {
            window.push_back(transformPoint(here.transform, p));
        }
        for (const Plane& p : frustum) {
            window = clipPolygon(window, p);
        }
        for (const Plane& p : here.clip) {
            window = clipPolygon(window, p);
        }
        return window;
    };

    struct Candidate {
        PortalView view;
        double size = 0.0;
    };
    // One depth at a time, so nearer views always win. Within a depth, the
    // biggest windows win when the budget runs out, so what is dropped is
    // what is least seen, and it changes little as the eye moves.
    std::size_t levelStart = 0;
    while (levelStart < views.size() && views.size() < options.maxViews) {
        const std::size_t levelEnd = views.size();
        std::vector<Candidate> next;
        for (std::size_t i = levelStart; i < levelEnd; ++i) {
            const PortalView& here = views[i];
            if (here.depth >= options.maxDepth) {
                continue;
            }
            static const HyperCell kBoundless;
            const HyperCell& cell = space != nullptr ? space->cell(here.cell) : kBoundless;
            for (const CellPortal& portal : cell.portals) {
                if (portal.outline.size() < 3) {
                    continue;
                }
                // The eye must be on this cell's side of the face to look through it.
                const Vec3 normal = normalize(transformDirection(here.transform, portal.normal));
                const Vec3 onFace = transformPoint(here.transform, portal.center);
                if (dot(normal, eye - onFace) >= -1e-5f) {
                    continue;
                }
                const std::vector<Vec3> window = visible(here, portal.outline);
                const double size = solidAngle(window, eye);
                if (window.size() < 3 || size < options.minSolidAngle) {
                    continue;
                }
                const CellPortal* back = space->portal(portal.neighbor, here.cell);
                if (back == nullptr) {
                    continue;
                }
                Candidate c;
                c.size = size;
                c.view.cell = portal.neighbor;
                c.view.transform = here.transform * back->toNeighbor;
                c.view.clip = windowPlanes(window, eye, maxEdges);
                // Only what lies beyond the face, plus a hair in front of it, so
                // a floor lying exactly on the face is not cut away by rounding.
                const float slack = std::max(1e-3f, 1e-4f * cell.inradius);
                c.view.clip.push_back(Plane{normal, slack - dot(normal, onFace)});
                c.view.depth = here.depth + 1;
                c.view.parent = static_cast<int>(i);
                next.push_back(std::move(c));
            }
            // Wormhole mouths in this cell: windows onto what lies past the other mouth.
            for (std::size_t w = 0; w < wormholes.size(); ++w) {
                for (std::size_t end = 0; end < 2; ++end) {
                    const WormholeMouth& mouth = wormholes[w].mouths[end];
                    if (mouth.cell != here.cell || mouth.outline.size() < 3) {
                        continue;
                    }
                    // Looking out of a mouth, the mouth looked out of lies on
                    // the window itself: it is the way back, not a new window.
                    if (here.wormhole == static_cast<int>(w) &&
                        here.mouth == static_cast<int>(1 - end)) {
                        continue;
                    }
                    Vec3 normal = normalize(transformDirection(here.transform, mouth.normal));
                    const Vec3 center = transformPoint(here.transform, mouth.center);
                    const float side = dot(normal, eye - center);
                    if (std::abs(side) <= 1e-5f) {
                        continue; // edge on: nothing to see through
                    }
                    // Both sides are open: face the clip plane away from the eye.
                    if (side > 0.0f) {
                        normal = -normal;
                    }
                    const std::vector<Vec3> window = visible(here, mouth.outline);
                    const double size = solidAngle(window, eye);
                    if (window.size() < 3 || size < options.minSolidAngle) {
                        continue;
                    }
                    Candidate c;
                    c.size = size;
                    c.view.cell = wormholes[w].mouths[1 - end].cell;
                    c.view.transform = here.transform * wormholes[w].through[1 - end];
                    c.view.clip = windowPlanes(window, eye, maxMouthEdges);
                    c.view.clip.push_back(Plane{normal, -dot(normal, center)});
                    c.view.depth = here.depth + 1;
                    c.view.parent = static_cast<int>(i);
                    c.view.wormhole = static_cast<int>(w);
                    c.view.mouth = static_cast<int>(end);
                    next.push_back(std::move(c));
                }
            }
        }
        if (next.empty()) {
            break;
        }
        const std::size_t room = options.maxViews - views.size();
        if (next.size() > room) {
            std::stable_sort(next.begin(), next.end(), [](const Candidate& x, const Candidate& y) {
                return x.size > y.size;
            });
            next.resize(room);
            // Back in the order they were found, so a view's children stay together.
            std::stable_sort(next.begin(), next.end(), [](const Candidate& x, const Candidate& y) {
                return x.view.parent < y.view.parent;
            });
        }
        for (Candidate& c : next) {
            views.push_back(std::move(c.view));
        }
        levelStart = levelEnd;
    }
    return views;
}

} // namespace

std::vector<PortalView> portalViews(const HyperSpace& space, std::uint32_t eyeCell,
                                    const Mat4& eyeCellToWorld, Vec3 eye,
                                    const std::array<Plane, 6>& frustum,
                                    const PortalViewOptions& options,
                                    std::span<const Wormhole> wormholes) {
    return viewsFrom(&space, eyeCell, eyeCellToWorld, eye, frustum, options, wormholes);
}

std::vector<PortalView> portalViews(std::span<const Wormhole> wormholes, const Mat4& eyeToWorld,
                                    Vec3 eye, const std::array<Plane, 6>& frustum,
                                    const PortalViewOptions& options) {
    return viewsFrom(nullptr, 0, eyeToWorld, eye, frustum, options, wormholes);
}

std::vector<std::vector<Plane>> holes(const std::vector<PortalView>& views, std::size_t view,
                                      std::size_t maxHoles) {
    std::vector<std::vector<Plane>> out;
    if (view >= views.size()) {
        return out;
    }
    // Children come after their parent, breadth first, so the nearest first.
    for (std::size_t j = view + 1; j < views.size() && out.size() < maxHoles; ++j) {
        if (views[j].wormhole >= 0 && views[j].parent == static_cast<int>(view)) {
            out.push_back(views[j].clip);
        }
    }
    const PortalView& v = views[view];
    if (v.wormhole < 0 && v.parent >= 0) {
        for (auto& h : holes(views, static_cast<std::size_t>(v.parent), maxHoles)) {
            if (out.size() >= maxHoles) {
                break;
            }
            out.push_back(std::move(h));
        }
    }
    return out;
}

} // namespace splitter::ndim
