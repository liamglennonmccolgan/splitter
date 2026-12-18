#include "splitter/ndim/Projection.hpp"

#include <algorithm>
#include <cmath>

namespace splitter::ndim {

Vec3 toVec3(const VecN& v) {
    auto c = [&](std::size_t i) { return i < v.size() ? static_cast<float>(v[i]) : 0.0f; };
    return {c(0), c(1), c(2)};
}

VecN fromVec3(Vec3 v, std::size_t dimension) {
    VecN r(dimension);
    if (dimension > 0) {
        r[0] = v.x;
    }
    if (dimension > 1) {
        r[1] = v.y;
    }
    if (dimension > 2) {
        r[2] = v.z;
    }
    return r;
}

namespace {
float depthOf(const VecN& v, double circumradius) {
    if (v.size() <= 3 || circumradius <= 0.0) {
        return 0.0f;
    }
    return static_cast<float>(v[v.size() - 1] / circumradius);
}
} // namespace

Projected3D projectOrthographic(const std::vector<VecN>& points, double circumradius) {
    Projected3D out;
    out.points.reserve(points.size());
    out.depth.reserve(points.size());
    for (const VecN& p : points) {
        out.points.push_back(toVec3(p));
        out.depth.push_back(depthOf(p, circumradius));
    }
    return out;
}

Projected3D projectPerspective(const std::vector<VecN>& points, double viewDistance,
                               double circumradius) {
    Projected3D out;
    out.points.reserve(points.size());
    out.depth.reserve(points.size());
    const double minGap = std::max(viewDistance * 1e-3, 1e-6);
    for (const VecN& p : points) {
        out.depth.push_back(depthOf(p, circumradius));
        VecN v = p;
        for (std::size_t n = v.size(); n > 3; --n) {
            const double gap = std::max(viewDistance - v[n - 1], minGap);
            const double s = viewDistance / gap;
            for (std::size_t i = 0; i + 1 < n; ++i) {
                v[i] *= s;
            }
        }
        out.points.push_back(toVec3(v));
    }
    return out;
}

Polytope slice(const Polytope& shape, const VecN& normalIn, double offset) {
    const std::size_t n = shape.dimension;
    if (n < 2 || normalIn.size() != n) {
        return {};
    }
    const VecN normal = normalize(normalIn);
    // Coordinates in the hyperplane: the other axes if the normal is one.
    std::vector<VecN> basis;
    std::size_t axisIndex = n;
    for (std::size_t i = 0; i < n; ++i) {
        if (std::abs(std::abs(normal[i]) - 1.0) < 1e-12) {
            axisIndex = i;
        }
    }
    if (axisIndex < n) {
        for (std::size_t i = 0; i < n; ++i) {
            if (i != axisIndex) {
                basis.push_back(VecN::axis(n, i));
            }
        }
    } else {
        std::vector<VecN> candidates{normal};
        for (std::size_t i = 0; i < n; ++i) {
            candidates.push_back(VecN::axis(n, i));
        }
        basis = orthonormalBasis(candidates);
        basis.erase(basis.begin()); // drop the normal itself
    }

    std::vector<double> side(shape.vertices.size());
    double scale = 0.0;
    for (std::size_t i = 0; i < shape.vertices.size(); ++i) {
        side[i] = dot(normal, shape.vertices[i]) - offset;
        scale = std::max(scale, length(shape.vertices[i]));
    }
    const double eps = 1e-9 * std::max(scale, 1.0);
    std::vector<VecN> cut;
    for (std::size_t i = 0; i < shape.vertices.size(); ++i) {
        if (std::abs(side[i]) <= eps) {
            cut.push_back(shape.vertices[i]);
        }
    }
    for (const auto& [a, b] : shape.edges()) {
        const double sa = side[a];
        const double sb = side[b];
        if ((sa < -eps && sb > eps) || (sa > eps && sb < -eps)) {
            const double t = sa / (sa - sb);
            cut.push_back(shape.vertices[a] + (shape.vertices[b] - shape.vertices[a]) * t);
        }
    }
    if (cut.empty()) {
        return {};
    }
    const VecN origin = normal * offset;
    std::vector<VecN> local;
    for (const VecN& p : cut) {
        VecN c(n - 1);
        for (std::size_t j = 0; j < basis.size() && j < n - 1; ++j) {
            c[j] = dot(basis[j], p - origin);
        }
        local.push_back(std::move(c));
    }
    return convexHull(local);
}

FaceTriangles triangulateFaces(const Polytope& shape, bool doubleSided) {
    FaceTriangles out;
    for (std::size_t f = 0; f < shape.count(2); ++f) {
        const std::vector<std::uint32_t> loop = shape.polygonLoop(f);
        for (std::size_t i = 1; i + 1 < loop.size(); ++i) {
            out.indices.insert(out.indices.end(), {loop[0], loop[i], loop[i + 1]});
            out.faceOfTriangle.push_back(static_cast<std::uint32_t>(f));
            if (doubleSided) {
                out.indices.insert(out.indices.end(), {loop[0], loop[i + 1], loop[i]});
                out.faceOfTriangle.push_back(static_cast<std::uint32_t>(f));
            }
        }
    }
    return out;
}

} // namespace splitter::ndim
