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

} // namespace

std::vector<PortalView> portalViews(const HyperSpace& space, std::uint32_t eyeCell,
                                    const Mat4& eyeCellToWorld, Vec3 eye,
                                    const std::array<Plane, 6>& frustum,
                                    const PortalViewOptions& options,
                                    std::span<const Wormhole> wormholes) {
    std::vector<PortalView> views;
    if (eyeCell >= space.cellCount()) {
        return views;
    }
    views.push_back({eyeCell, eyeCellToWorld, {}, 0, -1});
    const std::size_t maxEdges = options.maxPlanes > 1 ? options.maxPlanes - 1 : 1;
    const std::size_t maxMouthEdges =
        std::min(maxEdges, options.maxMouthPlanes > 1 ? options.maxMouthPlanes - 1 : 1);
    // Breadth first, so the nearest views are kept when the budget runs out.
    for (std::size_t i = 0; i < views.size() && views.size() < options.maxViews; ++i) {
        if (views[i].depth >= options.maxDepth) {
            continue;
        }
        const PortalView here = views[i];
        const HyperCell& cell = space.cell(here.cell);
        for (const CellPortal& portal : cell.portals) {
            if (views.size() >= options.maxViews) {
                break;
            }
            if (portal.outline.size() < 3) {
                continue;
            }
            // The eye must be on this cell's side of the face to look through it.
            const Vec3 normal = normalize(transformDirection(here.transform, portal.normal));
            const Vec3 onFace = transformPoint(here.transform, portal.center);
            if (dot(normal, eye - onFace) >= -1e-5f) {
                continue;
            }
            std::vector<Vec3> window;
            window.reserve(portal.outline.size());
            for (Vec3 p : portal.outline) {
                window.push_back(transformPoint(here.transform, p));
            }
            for (const Plane& p : frustum) {
                window = clipPolygon(window, p);
            }
            for (const Plane& p : here.clip) {
                window = clipPolygon(window, p);
            }
            if (window.size() < 3) {
                continue;
            }
            const CellPortal* back = space.portal(portal.neighbor, here.cell);
            if (back == nullptr) {
                continue;
            }
            PortalView next;
            next.cell = portal.neighbor;
            next.transform = here.transform * back->toNeighbor;
            next.clip = windowPlanes(window, eye, maxEdges);
            // Only what lies beyond the face, plus a hair in front of it, so a
            // floor lying exactly on the face is not cut away by rounding.
            const float slack = std::max(1e-3f, 1e-4f * cell.inradius);
            next.clip.push_back(Plane{normal, slack - dot(normal, onFace)});
            next.depth = here.depth + 1;
            next.parent = static_cast<int>(i);
            views.push_back(std::move(next));
        }
        // Wormhole mouths in this cell: windows onto what lies past the other mouth.
        for (std::size_t w = 0; w < wormholes.size(); ++w) {
            for (std::size_t end = 0; end < 2; ++end) {
                const WormholeMouth& mouth = wormholes[w].mouths[end];
                if (mouth.cell != here.cell || mouth.outline.size() < 3 ||
                    views.size() >= options.maxViews) {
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
                std::vector<Vec3> window;
                window.reserve(mouth.outline.size());
                for (Vec3 p : mouth.outline) {
                    window.push_back(transformPoint(here.transform, p));
                }
                for (const Plane& p : frustum) {
                    window = clipPolygon(window, p);
                }
                for (const Plane& p : here.clip) {
                    window = clipPolygon(window, p);
                }
                if (window.size() < 3) {
                    continue;
                }
                PortalView next;
                next.cell = wormholes[w].mouths[1 - end].cell;
                next.transform = here.transform * wormholes[w].through[1 - end];
                next.clip = windowPlanes(window, eye, maxMouthEdges);
                next.clip.push_back(Plane{normal, -dot(normal, center)});
                next.depth = here.depth + 1;
                next.parent = static_cast<int>(i);
                next.wormhole = static_cast<int>(w);
                next.mouth = static_cast<int>(end);
                views.push_back(std::move(next));
            }
        }
    }
    return views;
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
