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
                                    const PortalViewOptions& options) {
    std::vector<PortalView> views;
    if (eyeCell >= space.cellCount()) {
        return views;
    }
    views.push_back({eyeCell, eyeCellToWorld, {}, 0, -1});
    const std::size_t maxEdges = options.maxPlanes > 1 ? options.maxPlanes - 1 : 1;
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
    }
    return views;
}

} // namespace splitter::ndim
