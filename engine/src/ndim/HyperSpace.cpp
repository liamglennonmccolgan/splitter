#include "splitter/ndim/HyperSpace.hpp"

#include "splitter/ndim/Projection.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>
#include <set>

namespace splitter::ndim {

namespace {

/// `v` with its components along `against` removed.
VecN orthogonalize(VecN v, const std::vector<VecN>& against) {
    for (int pass = 0; pass < 2; ++pass) {
        for (const VecN& a : against) {
            v -= a * dot(a, v);
        }
    }
    return v;
}

/// The first of `axes` (global axis indices) whose part orthogonal to
/// `against` is long enough, normalized.
VecN pickAxis(std::size_t n, std::initializer_list<std::size_t> axes,
              const std::vector<VecN>& against) {
    VecN best;
    double bestLen = -1.0;
    for (std::size_t a : axes) {
        if (a >= n) {
            continue;
        }
        const VecN v = orthogonalize(VecN::axis(n, a), against);
        const double len = length(v);
        if (len > 0.3) {
            return v / len;
        }
        if (len > bestLen) {
            bestLen = len;
            best = v;
        }
    }
    return normalize(best);
}

/// Faces of rank 1 inside face `index` of rank `rank`.
void collectEdges(const Polytope& p, std::size_t rank, std::uint32_t index,
                  std::set<std::uint32_t>& out) {
    if (rank == 1) {
        out.insert(index);
        return;
    }
    for (std::uint32_t b : p.faces[rank][index].boundary) {
        collectEdges(p, rank - 1, b, out);
    }
}

Mat4 makeRigid(const float linear[3][3], Vec3 translation) {
    Mat4 m;
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            m.at(r, c) = linear[r][c];
        }
    }
    m.at(0, 3) = translation.x;
    m.at(1, 3) = translation.y;
    m.at(2, 3) = translation.z;
    return m;
}

Quat rotationOf(const Mat4& m) {
    return normalize(Quat::fromMatrix(m));
}

struct PlacedCell {
    std::vector<Vec3> vertices;
    std::vector<std::pair<Vec3, float>> planes;
};

PlacedCell place(const HyperCell& cell, const Mat4& transform) {
    PlacedCell p;
    for (Vec3 v : cell.vertices) {
        p.vertices.push_back(transformPoint(transform, v));
    }
    for (const CellPortal& portal : cell.portals) {
        const Vec3 n = normalize(transformDirection(transform, portal.normal));
        const Vec3 q = transformPoint(transform, portal.normal * portal.distance);
        p.planes.emplace_back(n, dot(n, q));
    }
    return p;
}

bool separatedBy(const PlacedCell& planesOf, const PlacedCell& pointsOf, float tolerance) {
    for (const auto& [n, d] : planesOf.planes) {
        bool allOutside = true;
        for (Vec3 v : pointsOf.vertices) {
            if (dot(n, v) - d < -tolerance) {
                allOutside = false;
                break;
            }
        }
        if (allOutside) {
            return true;
        }
    }
    return false;
}

} // namespace

std::optional<HyperSpace> HyperSpace::build(const Polytope& input, float edgeLength) {
    if ((input.rank != 3 && input.rank != 4) || input.vertices.empty()) {
        return std::nullopt;
    }
    HyperSpace space;
    const std::size_t n = input.rank;

    // Bring the shape into its own n-dimensional space, centered and scaled.
    Polytope shape = input;
    const VecN c = input.center();
    if (input.dimension != n) {
        std::vector<VecN> diffs;
        for (const VecN& v : input.vertices) {
            diffs.push_back(v - c);
        }
        // Coordinates in the shape's own span, following the input's axes in
        // order where they lie in it (a cube in the xyw space keeps x, y, w).
        const std::vector<VecN> spanBasis = orthonormalBasis(diffs);
        std::vector<VecN> basis;
        for (std::size_t a = 0; a < input.dimension; ++a) {
            const VecN axis = VecN::axis(input.dimension, a);
            VecN inSpan(input.dimension);
            for (const VecN& b : spanBasis) {
                inSpan += b * dot(b, axis);
            }
            basis.push_back(inSpan);
        }
        basis = orthonormalBasis(basis);
        basis.resize(std::min(basis.size(), n));
        shape.dimension = n;
        for (VecN& v : shape.vertices) {
            VecN local(n);
            for (std::size_t j = 0; j < basis.size(); ++j) {
                local[j] = dot(basis[j], v - c);
            }
            v = std::move(local);
        }
    } else {
        shape = input.translated(-c);
    }
    const double edge = shape.shortestEdge();
    if (edge <= 0.0) {
        return std::nullopt;
    }
    shape = shape.scaled(static_cast<double>(edgeLength) / edge);

    const auto& facets = shape.facets();
    const auto& ridges = shape.facesOfRank(n - 2);
    std::vector<std::vector<std::uint32_t>> ridgeOwners(ridges.size());
    for (std::uint32_t f = 0; f < facets.size(); ++f) {
        for (std::uint32_t r : facets[f].boundary) {
            ridgeOwners[r].push_back(f);
        }
    }

    space.m_cells.resize(facets.size());
    for (std::uint32_t f = 0; f < facets.size(); ++f) {
        HyperCell& cell = space.m_cells[f];
        const Face& facet = facets[f];
        cell.center = shape.faceCenter(n - 1, f);
        std::vector<VecN> diffs;
        for (std::uint32_t v : facet.vertices) {
            diffs.push_back(shape.vertices[v] - cell.center);
        }
        const std::vector<VecN> inPlane = orthonormalBasis(diffs);
        cell.normal = normalize(orthogonalize(cell.center, inPlane));
        if (dot(cell.normal, cell.center) < 0.0) {
            cell.normal = -cell.normal;
        }

        // The local frame (see the header).
        VecN x;
        VecN y;
        VecN z;
        if (n == 4) {
            y = pickAxis(n, {1, 0, 2, 3}, {cell.normal});
            x = pickAxis(n, {0, 2, 3, 1}, {cell.normal, y});
            z = pickAxis(n, {2, 3, 0, 1}, {cell.normal, y, x});
            MatN frame(n);
            for (std::size_t r = 0; r < n; ++r) {
                frame.at(r, 0) = x[r];
                frame.at(r, 1) = y[r];
                frame.at(r, 2) = z[r];
                frame.at(r, 3) = cell.normal[r];
            }
            if (frame.determinant() < 0.0) {
                z = -z;
            }
        } else {
            y = cell.normal;
            x = pickAxis(n, {0, 2, 1}, {y});
            z = pickAxis(n, {2, 0, 1}, {y, x});
            MatN frame(n);
            for (std::size_t r = 0; r < n; ++r) {
                frame.at(r, 0) = x[r];
                frame.at(r, 1) = y[r];
                frame.at(r, 2) = z[r];
            }
            if (frame.determinant() < 0.0) {
                z = -z;
            }
        }
        cell.axes = {x, y, z};

        for (std::uint32_t v : facet.vertices) {
            cell.polytopeVertices.push_back(v);
            cell.vertices.push_back(space.toLocal(f, shape.vertices[v]));
        }
        std::set<std::uint32_t> edgeIds;
        collectEdges(shape, n - 1, f, edgeIds);
        for (std::uint32_t e : edgeIds) {
            const Face& edgeFace = shape.faces[1][e];
            auto localIndex = [&](std::uint32_t v) {
                const auto it =
                    std::find(cell.polytopeVertices.begin(), cell.polytopeVertices.end(), v);
                return static_cast<std::uint32_t>(it - cell.polytopeVertices.begin());
            };
            cell.edges.emplace_back(localIndex(edgeFace.vertices[0]),
                                    localIndex(edgeFace.vertices[1]));
        }
        for (Vec3 v : cell.vertices) {
            cell.circumradius = std::max(cell.circumradius, length(v));
        }
    }

    // Portals, now that every cell has its frame.
    for (std::uint32_t f = 0; f < facets.size(); ++f) {
        HyperCell& cell = space.m_cells[f];
        cell.inradius = std::numeric_limits<float>::max();
        for (std::uint32_t r : facets[f].boundary) {
            std::uint32_t other = f;
            for (std::uint32_t owner : ridgeOwners[r]) {
                if (owner != f) {
                    other = owner;
                }
            }
            if (other == f) {
                continue;
            }
            const HyperCell& neighbor = space.m_cells[other];
            CellPortal portal;
            portal.ridge = r;
            portal.neighbor = other;

            std::vector<Vec3> local;
            std::vector<VecN> ridgePoints;
            for (std::uint32_t v : ridges[r].vertices) {
                ridgePoints.push_back(shape.vertices[v]);
                local.push_back(space.toLocal(f, shape.vertices[v]));
            }
            Vec3 center;
            for (Vec3 p : local) {
                center += p;
            }
            center = center / static_cast<float>(local.size());
            std::vector<VecN> span;
            for (Vec3 p : local) {
                span.push_back(VecN{p.x - local[0].x, p.y - local[0].y, p.z - local[0].z});
            }
            if (n == 3) {
                span.push_back(VecN{0.0, 1.0, 0.0}); // the face's plane stands upright
            }
            const VecN normal3 = normalize(orthogonalize(
                VecN{center.x, center.y, center.z}, orthonormalBasis(span, 1e-4 * edgeLength)));
            portal.normal = toVec3(normal3);
            portal.distance = dot(portal.normal, center);
            portal.center = center;
            if (n == 4) {
                for (std::uint32_t v : shape.polygonLoop(r)) {
                    portal.outline.push_back(space.toLocal(f, shape.vertices[v]));
                }
            } else if (local.size() == 2) {
                const Vec3 up{0.0f, 4.0f * edgeLength, 0.0f};
                portal.outline = {local[0] - up, local[1] - up, local[1] + up, local[0] + up};
            }
            cell.inradius = std::min(cell.inradius, portal.distance);

            // Fold this cell about the shared face onto the neighbor's space.
            const VecN pivot = centroid(ridgePoints);
            const MatN fold = MatN::rotationBetween(cell.normal, neighbor.normal);
            float linear[3][3];
            for (std::size_t col = 0; col < 3; ++col) {
                const VecN mapped = fold * cell.axes[col];
                for (std::size_t row = 0; row < 3; ++row) {
                    linear[row][col] = static_cast<float>(dot(neighbor.axes[row], mapped));
                }
            }
            const VecN origin = pivot + fold * (cell.center - pivot) - neighbor.center;
            const Vec3 translation{static_cast<float>(dot(neighbor.axes[0], origin)),
                                   static_cast<float>(dot(neighbor.axes[1], origin)),
                                   static_cast<float>(dot(neighbor.axes[2], origin))};
            portal.toNeighbor = makeRigid(linear, translation);
            cell.portals.push_back(portal);
        }
        if (cell.portals.empty()) {
            cell.inradius = 0.0f;
        }
    }
    space.m_shape = std::move(shape);
    return space;
}

VecN HyperSpace::toGlobal(std::uint32_t cellIndex, Vec3 local) const {
    const HyperCell& c = m_cells.at(cellIndex);
    return c.center + c.axes[0] * local.x + c.axes[1] * local.y + c.axes[2] * local.z;
}

Vec3 HyperSpace::toLocal(std::uint32_t cellIndex, const VecN& point) const {
    const HyperCell& c = m_cells.at(cellIndex);
    const VecN d = point - c.center;
    return {static_cast<float>(dot(c.axes[0], d)), static_cast<float>(dot(c.axes[1], d)),
            static_cast<float>(dot(c.axes[2], d))};
}

std::pair<std::uint32_t, Vec3> HyperSpace::locate(const VecN& point) const {
    std::uint32_t best = 0;
    double bestRatio = -std::numeric_limits<double>::max();
    for (std::uint32_t i = 0; i < m_cells.size(); ++i) {
        const HyperCell& c = m_cells[i];
        const double ratio = dot(c.normal, point) / dot(c.normal, c.center);
        if (ratio > bestRatio) {
            bestRatio = ratio;
            best = i;
        }
    }
    if (m_cells.empty()) {
        return {0, {}};
    }
    return {best, toLocal(best, point)};
}

HyperLocation HyperSpace::move(std::uint32_t cellIndex, Vec3 position, Quat rotation) const {
    return move(cellIndex, Vec3{}, position, rotation);
}

HyperLocation HyperSpace::move(std::uint32_t cellIndex, Vec3 from, Vec3 to, Quat rotation) const {
    HyperLocation loc;
    loc.cell = cellIndex;
    loc.position = to;
    loc.rotation = rotation;
    if (cellIndex >= m_cells.size()) {
        return loc;
    }
    for (int step = 0; step < 16; ++step) {
        const HyperCell& c = m_cells[loc.cell];
        const float eps = 1e-5f * std::max(c.inradius, 1e-3f);
        const Vec3 along = loc.position - from;
        // The first face the segment meets on its way out of the cell.
        const CellPortal* through = nullptr;
        float first = std::numeric_limits<float>::max();
        for (const CellPortal& p : c.portals) {
            const float past = dot(p.normal, loc.position) - p.distance;
            const float rate = dot(p.normal, along);
            if (past <= eps || rate <= 0.0f) {
                continue;
            }
            const float t = (p.distance - dot(p.normal, from)) / rate;
            if (t < first) {
                first = t;
                through = &p;
            }
        }
        if (through == nullptr) {
            // Outside a face the segment doesn't head through (it started
            // outside): leave by the face it is furthest past.
            float worst = eps;
            for (const CellPortal& p : c.portals) {
                const float past = dot(p.normal, loc.position) - p.distance;
                if (past > worst) {
                    worst = past;
                    through = &p;
                }
            }
            if (through == nullptr) {
                break;
            }
            first = 1.0f;
        }
        // Carry on from where the segment met the face.
        from = transformPoint(through->toNeighbor, from + along * std::clamp(first, 0.0f, 1.0f));
        loc.position = transformPoint(through->toNeighbor, loc.position);
        loc.rotation = normalize(rotationOf(through->toNeighbor) * loc.rotation);
        loc.jump = through->toNeighbor * loc.jump;
        loc.cell = through->neighbor;
        ++loc.crossings;
    }
    return loc;
}

const CellPortal* HyperSpace::portal(std::uint32_t from, std::uint32_t to) const {
    if (from >= m_cells.size()) {
        return nullptr;
    }
    for (const CellPortal& p : m_cells[from].portals) {
        if (p.neighbor == to) {
            return &p;
        }
    }
    return nullptr;
}

std::vector<std::uint32_t> HyperSpace::path(std::uint32_t from, std::uint32_t to) const {
    if (from >= m_cells.size() || to >= m_cells.size()) {
        return {};
    }
    std::vector<std::int64_t> previous(m_cells.size(), -1);
    std::deque<std::uint32_t> queue{from};
    previous[from] = from;
    while (!queue.empty() && previous[to] < 0) {
        const std::uint32_t c = queue.front();
        queue.pop_front();
        for (const CellPortal& p : m_cells[c].portals) {
            if (previous[p.neighbor] < 0) {
                previous[p.neighbor] = c;
                queue.push_back(p.neighbor);
            }
        }
    }
    if (previous[to] < 0) {
        return {};
    }
    std::vector<std::uint32_t> out{to};
    while (out.back() != from) {
        out.push_back(static_cast<std::uint32_t>(previous[out.back()]));
    }
    std::reverse(out.begin(), out.end());
    return out;
}

Mat4 HyperSpace::transformAlong(const std::vector<std::uint32_t>& cellsOnPath) const {
    Mat4 m;
    for (std::size_t i = 0; i + 1 < cellsOnPath.size(); ++i) {
        const CellPortal* back = portal(cellsOnPath[i + 1], cellsOnPath[i]);
        if (back == nullptr) {
            break;
        }
        m = m * back->toNeighbor;
    }
    return m;
}

std::vector<CellPlacement> HyperSpace::unfold(std::uint32_t center, int maxDepth) const {
    std::vector<CellPlacement> out;
    if (center >= m_cells.size()) {
        return out;
    }
    std::vector<bool> done(m_cells.size(), false);
    std::vector<PlacedCell> placed;
    out.push_back({center, Mat4::identity(), 0});
    placed.push_back(place(m_cells[center], Mat4::identity()));
    done[center] = true;
    for (std::size_t i = 0; i < out.size(); ++i) {
        const CellPlacement here = out[i];
        if (here.depth >= maxDepth) {
            continue;
        }
        for (const CellPortal& p : m_cells[here.cell].portals) {
            if (done[p.neighbor]) {
                continue;
            }
            const CellPortal* back = portal(p.neighbor, here.cell);
            if (back == nullptr) {
                continue;
            }
            const Mat4 transform = here.transform * back->toNeighbor;
            const HyperCell& next = m_cells[p.neighbor];
            PlacedCell candidate = place(next, transform);
            const float tolerance = 0.02f * next.inradius;
            bool overlaps = false;
            for (const PlacedCell& other : placed) {
                if (!separatedBy(other, candidate, tolerance) &&
                    !separatedBy(candidate, other, tolerance)) {
                    overlaps = true;
                    break;
                }
            }
            if (overlaps) {
                continue;
            }
            done[p.neighbor] = true;
            out.push_back({p.neighbor, transform, here.depth + 1});
            placed.push_back(std::move(candidate));
        }
    }
    return out;
}

} // namespace splitter::ndim
