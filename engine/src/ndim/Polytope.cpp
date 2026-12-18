// Polytope queries and the N-dimensional convex hull.
//
// The hull is found by gift wrapping, one rank at a time: a first facet is
// found by tilting a supporting hyperplane until it rests on a full facet,
// then each ridge of each facet is used as a hinge to swing the hyperplane
// onto the neighboring facet. A facet's ridges are its own facets, found the
// same way one dimension down, so the whole face lattice falls out of the
// recursion. Faces are identified by the set of input points they contain,
// which makes shared faces (a ridge seen from both of its facets) merge
// without any geometric comparison.

#include "splitter/ndim/Polytope.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>
#include <map>
#include <set>

namespace splitter::ndim {

namespace {

using Index = std::uint32_t;
using IndexSet = std::vector<Index>;

const std::vector<Face>& emptyFaces() {
    static const std::vector<Face> none;
    return none;
}

class LatticeBuilder {
public:
    LatticeBuilder(const std::vector<VecN>& points, double epsilon)
        : m_points(points), m_eps(epsilon) {}

    /// The id of the face made of `set` (of rank `rank`), building it and
    /// everything below it on first use.
    Index face(const IndexSet& set, std::size_t rank) {
        if (m_ids.size() <= rank) {
            m_ids.resize(rank + 1);
            faces.resize(rank + 1);
        }
        if (auto it = m_ids[rank].find(set); it != m_ids[rank].end()) {
            return it->second;
        }
        const auto id = static_cast<Index>(faces[rank].size());
        m_ids[rank].emplace(set, id);
        faces[rank].push_back(Face{set, {}});
        if (rank > 0) {
            std::vector<Index> boundary;
            for (const IndexSet& facet : facetsOf(set, rank)) {
                boundary.push_back(face(facet, rank - 1));
            }
            std::sort(boundary.begin(), boundary.end());
            faces[rank][id].boundary = std::move(boundary);
        }
        return id;
    }

    std::vector<std::vector<Face>> faces;

private:
    /// The facets of the rank-`rank` face spanned by `set`, as subsets of it.
    const std::vector<IndexSet>& facetsOf(const IndexSet& set, std::size_t rank) {
        if (auto it = m_facetCache.find(set); it != m_facetCache.end()) {
            return it->second;
        }
        std::vector<IndexSet> result = computeFacets(set, rank);
        return m_facetCache.emplace(set, std::move(result)).first->second;
    }

    std::vector<IndexSet> computeFacets(const IndexSet& set, std::size_t rank) {
        // Coordinates of the set within its own affine span.
        const VecN& origin = m_points[set.front()];
        std::vector<VecN> diffs;
        diffs.reserve(set.size());
        for (Index i : set) {
            diffs.push_back(m_points[i] - origin);
        }
        const std::vector<VecN> basis = orthonormalBasis(diffs, m_eps);
        if (basis.size() != rank) {
            return {}; // degenerate (should not happen for consistent input)
        }
        std::vector<VecN> local;
        local.reserve(set.size());
        for (const VecN& d : diffs) {
            VecN c(rank);
            for (std::size_t j = 0; j < rank; ++j) {
                c[j] = dot(basis[j], d);
            }
            local.push_back(std::move(c));
        }
        if (rank == 1) {
            std::size_t lo = 0;
            std::size_t hi = 0;
            for (std::size_t i = 1; i < local.size(); ++i) {
                if (local[i][0] < local[lo][0]) {
                    lo = i;
                }
                if (local[i][0] > local[hi][0]) {
                    hi = i;
                }
            }
            return {{set[lo]}, {set[hi]}};
        }
        return giftWrap(set, local, rank);
    }

    struct Hyperplane {
        VecN normal;
        std::vector<std::size_t> contact; // positions into the local arrays
    };

    [[nodiscard]] std::size_t affineRank(const std::vector<VecN>& local,
                                         const std::vector<std::size_t>& members) const {
        std::vector<VecN> diffs;
        for (std::size_t m : members) {
            diffs.push_back(local[m] - local[members.front()]);
        }
        return orthonormalBasis(diffs, m_eps).size();
    }

    /// Swings the hyperplane with `normal` about the points `pivot` (which it
    /// contains), turning the normal toward `u`, until it touches more points.
    [[nodiscard]] Hyperplane swing(const std::vector<VecN>& local, const VecN& normal,
                                   const VecN& u, const VecN& pivotPoint) const {
        double best = std::numeric_limits<double>::max();
        for (const VecN& p : local) {
            const VecN v = p - pivotPoint;
            const double b = dot(v, normal);
            if (b > -m_eps) {
                continue; // on the current hyperplane
            }
            const double theta = std::atan2(-b, dot(v, u));
            best = std::min(best, theta);
        }
        Hyperplane h;
        if (best == std::numeric_limits<double>::max()) {
            h.normal = normal;
        } else {
            h.normal = normalize(normal * std::cos(best) + u * std::sin(best));
        }
        for (std::size_t i = 0; i < local.size(); ++i) {
            if (std::abs(dot(local[i] - pivotPoint, h.normal)) <= m_eps) {
                h.contact.push_back(i);
            }
        }
        return h;
    }

    std::vector<IndexSet> giftWrap(const IndexSet& set, const std::vector<VecN>& local,
                                   std::size_t k) {
        auto toGlobal = [&](const std::vector<std::size_t>& members) {
            IndexSet g;
            g.reserve(members.size());
            for (std::size_t m : members) {
                g.push_back(set[m]);
            }
            std::sort(g.begin(), g.end());
            return g;
        };

        // A first facet: start from the supporting hyperplane along +x and
        // tilt it until it rests on k points in general position.
        Hyperplane first;
        first.normal = VecN::axis(k, 0);
        {
            double top = -std::numeric_limits<double>::max();
            for (const VecN& p : local) {
                top = std::max(top, p[0]);
            }
            for (std::size_t i = 0; i < local.size(); ++i) {
                if (local[i][0] >= top - m_eps) {
                    first.contact.push_back(i);
                }
            }
        }
        while (affineRank(local, first.contact) < k - 1) {
            std::vector<VecN> span{first.normal};
            for (std::size_t m : first.contact) {
                span.push_back(local[m] - local[first.contact.front()]);
            }
            const std::vector<VecN> b = orthonormalBasis(span, m_eps);
            VecN u;
            double bestLen = -1.0;
            for (std::size_t a = 0; a < k; ++a) {
                VecN v = VecN::axis(k, a);
                for (const VecN& e : b) {
                    v -= e * dot(e, v);
                }
                if (length(v) > bestLen) {
                    bestLen = length(v);
                    u = v;
                }
            }
            first = swing(local, first.normal, normalize(u), local[first.contact.front()]);
        }

        std::vector<IndexSet> result;
        std::set<IndexSet> seen;
        std::deque<Hyperplane> queue;
        seen.insert(toGlobal(first.contact));
        result.push_back(toGlobal(first.contact));
        queue.push_back(std::move(first));
        // Map from global index back to the local position.
        std::map<Index, std::size_t> position;
        for (std::size_t i = 0; i < set.size(); ++i) {
            position.emplace(set[i], i);
        }

        while (!queue.empty()) {
            const Hyperplane facet = std::move(queue.front());
            queue.pop_front();
            const IndexSet facetSet = toGlobal(facet.contact);
            std::vector<VecN> facetPoints;
            for (std::size_t m : facet.contact) {
                facetPoints.push_back(local[m]);
            }
            const VecN facetCenter = centroid(facetPoints);
            const std::vector<IndexSet> ridges = facetsOf(facetSet, k - 1);
            for (const IndexSet& ridge : ridges) {
                std::vector<VecN> span{facet.normal};
                std::vector<VecN> ridgePoints;
                for (Index g : ridge) {
                    ridgePoints.push_back(local[position.at(g)]);
                }
                for (const VecN& p : ridgePoints) {
                    span.push_back(p - ridgePoints.front());
                }
                const std::vector<VecN> b = orthonormalBasis(span, m_eps);
                VecN u = centroid(ridgePoints) - facetCenter;
                for (const VecN& e : b) {
                    u -= e * dot(e, u);
                }
                if (length(u) <= m_eps) {
                    continue;
                }
                Hyperplane next = swing(local, facet.normal, normalize(u), ridgePoints.front());
                IndexSet nextSet = toGlobal(next.contact);
                if (seen.insert(nextSet).second) {
                    result.push_back(std::move(nextSet));
                    queue.push_back(std::move(next));
                }
            }
        }
        return result;
    }

    const std::vector<VecN>& m_points;
    double m_eps;
    std::vector<std::map<IndexSet, Index>> m_ids;
    std::map<IndexSet, std::vector<IndexSet>> m_facetCache;
};

} // namespace

std::size_t Polytope::count(std::size_t k) const {
    return k < faces.size() ? faces[k].size() : 0;
}

const std::vector<Face>& Polytope::facesOfRank(std::size_t k) const {
    return k < faces.size() ? faces[k] : emptyFaces();
}

std::vector<std::pair<std::uint32_t, std::uint32_t>> Polytope::edges() const {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> out;
    for (const Face& e : facesOfRank(1)) {
        if (e.vertices.size() == 2) {
            out.emplace_back(e.vertices[0], e.vertices[1]);
        }
    }
    return out;
}

const std::vector<Face>& Polytope::facets() const {
    return rank == 0 ? emptyFaces() : facesOfRank(rank - 1);
}

std::vector<std::uint32_t> Polytope::polygonLoop(std::size_t index) const {
    const auto& polygons = facesOfRank(2);
    if (index >= polygons.size()) {
        return {};
    }
    const Face& face = polygons[index];
    std::map<std::uint32_t, std::vector<std::uint32_t>> next;
    for (std::uint32_t e : face.boundary) {
        const Face& edge = faces[1][e];
        if (edge.vertices.size() == 2) {
            next[edge.vertices[0]].push_back(edge.vertices[1]);
            next[edge.vertices[1]].push_back(edge.vertices[0]);
        }
    }
    std::vector<std::uint32_t> loop;
    if (next.empty()) {
        return loop;
    }
    std::uint32_t previous = next.begin()->first;
    std::uint32_t current = previous;
    loop.push_back(current);
    if (next[current].empty()) {
        return loop;
    }
    current = next[current].front();
    while (current != loop.front() && loop.size() <= face.vertices.size()) {
        loop.push_back(current);
        const auto& options = next[current];
        const std::uint32_t after =
            options.front() == previous && options.size() > 1 ? options[1] : options.front();
        previous = current;
        current = after;
    }
    return loop;
}

std::vector<std::vector<std::uint32_t>> Polytope::facetNeighbors() const {
    std::vector<std::vector<std::uint32_t>> out(facets().size());
    if (rank < 2) {
        return out;
    }
    std::vector<std::vector<std::uint32_t>> owners(count(rank - 2));
    const auto& fs = facets();
    for (std::uint32_t f = 0; f < fs.size(); ++f) {
        for (std::uint32_t r : fs[f].boundary) {
            owners[r].push_back(f);
        }
    }
    for (const auto& pair : owners) {
        for (std::uint32_t a : pair) {
            for (std::uint32_t b : pair) {
                if (a != b) {
                    out[a].push_back(b);
                }
            }
        }
    }
    for (auto& list : out) {
        std::sort(list.begin(), list.end());
        list.erase(std::unique(list.begin(), list.end()), list.end());
    }
    return out;
}

double Polytope::circumradius() const {
    const VecN c = center();
    double r = 0.0;
    for (const VecN& v : vertices) {
        r = std::max(r, distance(v, c));
    }
    return r;
}

double Polytope::shortestEdge() const {
    double best = 0.0;
    for (const auto& [a, b] : edges()) {
        const double d = distance(vertices[a], vertices[b]);
        if (best == 0.0 || d < best) {
            best = d;
        }
    }
    return best;
}

VecN Polytope::faceCenter(std::size_t rankK, std::size_t index) const {
    const auto& list = facesOfRank(rankK);
    if (index >= list.size()) {
        return VecN(dimension);
    }
    std::vector<VecN> pts;
    for (std::uint32_t v : list[index].vertices) {
        pts.push_back(vertices[v]);
    }
    return centroid(pts);
}

Polytope Polytope::transformed(const MatN& matrix, const VecN& offset) const {
    Polytope p = *this;
    for (VecN& v : p.vertices) {
        v = matrix * v;
        if (offset.size() == v.size()) {
            v += offset;
        }
    }
    return p;
}

Polytope Polytope::scaled(double factor) const {
    return transformed(MatN::scaling(dimension, factor));
}

Polytope Polytope::translated(const VecN& offset) const {
    Polytope p = *this;
    for (VecN& v : p.vertices) {
        v += offset;
    }
    return p;
}

Polytope Polytope::embedded(std::size_t newDimension) const {
    Polytope p = *this;
    p.dimension = newDimension;
    for (VecN& v : p.vertices) {
        v = v.resized(newDimension);
    }
    return p;
}

Polytope convexHull(const std::vector<VecN>& input, double epsilon) {
    Polytope result;
    if (input.empty()) {
        return result;
    }
    const std::size_t dim = input.front().size();
    result.dimension = dim;

    // Work at unit scale so one tolerance suits shapes of any size.
    const VecN c = centroid(input);
    double scale = 0.0;
    for (const VecN& p : input) {
        scale = std::max(scale, distance(p, c));
    }
    if (scale <= 0.0) {
        scale = 1.0;
    }
    std::vector<VecN> points;
    std::vector<VecN> originals;
    for (const VecN& p : input) {
        VecN n = (p.resized(dim) - c) / scale;
        bool duplicate = false;
        for (const VecN& q : points) {
            if (distance(q, n) <= epsilon * 10.0) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate) {
            points.push_back(std::move(n));
            originals.push_back(p.resized(dim));
        }
    }

    std::vector<VecN> diffs;
    for (const VecN& p : points) {
        diffs.push_back(p - points.front());
    }
    const std::size_t rank = orthonormalBasis(diffs, epsilon).size();
    result.rank = rank;

    LatticeBuilder builder(points, epsilon);
    IndexSet all(points.size());
    for (std::size_t i = 0; i < all.size(); ++i) {
        all[i] = static_cast<Index>(i);
    }
    if (rank == 0) {
        result.vertices = {originals.front()};
        result.faces = {{Face{{0}, {}}}};
        return result;
    }
    builder.face(all, rank);
    std::vector<std::vector<Face>>& faces = builder.faces;

    // Keep only the true vertices (rank-0 faces), numbered in input order.
    std::vector<Index> vertexPoints; // vertex id -> input point
    for (const Face& f : faces[0]) {
        vertexPoints.push_back(f.vertices.front());
    }
    std::vector<Index> order(vertexPoints.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
        order[i] = static_cast<Index>(i);
    }
    std::sort(order.begin(), order.end(),
              [&](Index a, Index b) { return vertexPoints[a] < vertexPoints[b]; });
    std::vector<Index> newIdOfOldFace(order.size());
    std::map<Index, Index> newIdOfPoint;
    for (std::size_t n = 0; n < order.size(); ++n) {
        newIdOfOldFace[order[n]] = static_cast<Index>(n);
        newIdOfPoint[vertexPoints[order[n]]] = static_cast<Index>(n);
        result.vertices.push_back(originals[vertexPoints[order[n]]]);
    }
    result.faces.resize(faces.size());
    result.faces[0].resize(order.size());
    for (std::size_t n = 0; n < order.size(); ++n) {
        result.faces[0][n].vertices = {static_cast<Index>(n)};
    }
    for (std::size_t k = 1; k < faces.size(); ++k) {
        for (Face f : faces[k]) {
            IndexSet kept;
            for (Index p : f.vertices) {
                if (auto it = newIdOfPoint.find(p); it != newIdOfPoint.end()) {
                    kept.push_back(it->second);
                }
            }
            std::sort(kept.begin(), kept.end());
            f.vertices = std::move(kept);
            if (k == 1) {
                for (Index& b : f.boundary) {
                    b = newIdOfOldFace[b];
                }
                std::sort(f.boundary.begin(), f.boundary.end());
            }
            result.faces[k].push_back(std::move(f));
        }
    }
    return result;
}

} // namespace splitter::ndim
