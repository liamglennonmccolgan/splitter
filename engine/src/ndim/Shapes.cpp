// Preset polytopes and operations that build new ones from old.

#include "splitter/ndim/Polytope.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <map>
#include <mutex>

namespace splitter::ndim::shapes {

namespace {

constexpr double kPhi = 1.6180339887498948482;
constexpr int kMaxDimension = 10;

/// Hull of the points, scaled so the circumradius is 1.
Polytope unitHull(std::vector<VecN> points) {
    const VecN c = centroid(points);
    double r = 0.0;
    for (VecN& p : points) {
        p -= c;
        r = std::max(r, length(p));
    }
    if (r > 0.0) {
        for (VecN& p : points) {
            p *= 1.0 / r;
        }
    }
    return convexHull(points);
}

/// Every sign combination of the nonzero entries of `v`.
void addSignVariants(const VecN& v, std::vector<VecN>& out) {
    std::vector<std::size_t> nonzero;
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (v[i] != 0.0) {
            nonzero.push_back(i);
        }
    }
    const std::size_t combos = std::size_t{1} << nonzero.size();
    for (std::size_t mask = 0; mask < combos; ++mask) {
        VecN s = v;
        for (std::size_t b = 0; b < nonzero.size(); ++b) {
            if ((mask >> b) & 1U) {
                s[nonzero[b]] = -s[nonzero[b]];
            }
        }
        out.push_back(std::move(s));
    }
}

/// Distinct points only (sign variants of zero entries repeat).
void dedupe(std::vector<VecN>& points) {
    std::vector<VecN> out;
    for (VecN& p : points) {
        const bool seen = std::any_of(out.begin(), out.end(),
                                      [&](const VecN& q) { return distance(p, q) < 1e-9; });
        if (!seen) {
            out.push_back(std::move(p));
        }
    }
    points = std::move(out);
}

/// All permutations (or only even ones) of `base`, with every sign combination.
std::vector<VecN> permutationsWithSigns(std::array<double, 4> base, bool evenOnly) {
    std::array<int, 4> idx{0, 1, 2, 3};
    std::vector<VecN> out;
    do {
        int inversions = 0;
        for (int i = 0; i < 4; ++i) {
            for (int j = i + 1; j < 4; ++j) {
                if (idx[static_cast<std::size_t>(i)] > idx[static_cast<std::size_t>(j)]) {
                    ++inversions;
                }
            }
        }
        if (evenOnly && inversions % 2 != 0) {
            continue;
        }
        VecN v(4);
        for (std::size_t i = 0; i < 4; ++i) {
            v[i] = base[static_cast<std::size_t>(idx[i])];
        }
        addSignVariants(v, out);
    } while (std::next_permutation(idx.begin(), idx.end()));
    dedupe(out);
    return out;
}

std::optional<int> parseInt(std::string_view text) {
    int value = 0;
    const auto* end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, value);
    if (ec != std::errc{} || ptr != end) {
        return std::nullopt;
    }
    return value;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && s.front() == ' ') {
        s.remove_prefix(1);
    }
    while (!s.empty() && s.back() == ' ') {
        s.remove_suffix(1);
    }
    return s;
}

} // namespace

Polytope polygon(int sides) {
    sides = std::max(sides, 3);
    std::vector<VecN> pts;
    for (int i = 0; i < sides; ++i) {
        const double a = 2.0 * std::acos(-1.0) * i / sides;
        pts.push_back(VecN{std::cos(a), std::sin(a)});
    }
    return convexHull(pts);
}

Polytope simplex(int dimension) {
    dimension = std::clamp(dimension, 1, kMaxDimension);
    const auto n = static_cast<std::size_t>(dimension);
    // The n+1 unit vectors of (n+1)-space lie on a hyperplane; express them
    // in an orthonormal basis of it.
    std::vector<VecN> corners;
    for (std::size_t i = 0; i <= n; ++i) {
        corners.push_back(VecN::axis(n + 1, i));
    }
    const VecN c = centroid(corners);
    std::vector<VecN> diffs;
    for (const VecN& p : corners) {
        diffs.push_back(p - c);
    }
    const std::vector<VecN> basis = orthonormalBasis(diffs);
    std::vector<VecN> pts;
    for (const VecN& d : diffs) {
        VecN v(n);
        for (std::size_t j = 0; j < n && j < basis.size(); ++j) {
            v[j] = dot(basis[j], d);
        }
        pts.push_back(std::move(v));
    }
    return unitHull(std::move(pts));
}

Polytope hypercube(int dimension) {
    dimension = std::clamp(dimension, 1, kMaxDimension);
    const auto n = static_cast<std::size_t>(dimension);
    std::vector<VecN> pts;
    addSignVariants(VecN(n, 1.0), pts);
    return unitHull(std::move(pts));
}

Polytope orthoplex(int dimension) {
    dimension = std::clamp(dimension, 1, kMaxDimension);
    const auto n = static_cast<std::size_t>(dimension);
    std::vector<VecN> pts;
    for (std::size_t i = 0; i < n; ++i) {
        pts.push_back(VecN::axis(n, i));
        pts.push_back(-VecN::axis(n, i));
    }
    return unitHull(std::move(pts));
}

Polytope icosahedron() {
    std::vector<VecN> pts;
    for (int cyc = 0; cyc < 3; ++cyc) {
        std::array<double, 3> base{0.0, 1.0, kPhi};
        VecN v(3);
        for (std::size_t i = 0; i < 3; ++i) {
            v[(i + static_cast<std::size_t>(cyc)) % 3] = base[i];
        }
        addSignVariants(v, pts);
    }
    return unitHull(std::move(pts));
}

Polytope dodecahedron() {
    return dual(icosahedron());
}

Polytope cell24() {
    return unitHull(permutationsWithSigns({1.0, 1.0, 0.0, 0.0}, false));
}

Polytope cell600() {
    std::vector<VecN> pts = permutationsWithSigns({0.5, 0.5, 0.5, 0.5}, false);
    for (const VecN& v : permutationsWithSigns({1.0, 0.0, 0.0, 0.0}, false)) {
        pts.push_back(v);
    }
    for (const VecN& v : permutationsWithSigns({kPhi / 2.0, 0.5, 0.5 / kPhi, 0.0}, true)) {
        pts.push_back(v);
    }
    return unitHull(std::move(pts));
}

Polytope cell120() {
    return dual(cell600());
}

Polytope prism(const Polytope& base, double height) {
    return product(base, hypercube(1).scaled(height / 2.0));
}

Polytope pyramid(const Polytope& base, double height) {
    const std::size_t n = base.dimension + 1;
    std::vector<VecN> pts;
    const VecN c = base.center();
    for (const VecN& v : base.vertices) {
        VecN p = (v - c).resized(n);
        p[n - 1] = -height / 4.0; // the centroid of a pyramid sits a quarter up
        pts.push_back(std::move(p));
    }
    VecN apex(n);
    apex[n - 1] = height * 0.75;
    pts.push_back(std::move(apex));
    return convexHull(pts);
}

Polytope product(const Polytope& a, const Polytope& b) {
    const std::size_t n = a.dimension + b.dimension;
    std::vector<VecN> pts;
    for (const VecN& va : a.vertices) {
        for (const VecN& vb : b.vertices) {
            VecN p(n);
            for (std::size_t i = 0; i < a.dimension; ++i) {
                p[i] = va[i];
            }
            for (std::size_t i = 0; i < b.dimension; ++i) {
                p[a.dimension + i] = vb[i];
            }
            pts.push_back(std::move(p));
        }
    }
    return convexHull(pts);
}

Polytope duoprism(int p, int q) {
    return product(polygon(p), polygon(q));
}

Polytope dual(const Polytope& p) {
    if (p.rank < 1 || p.rank != p.dimension) {
        return {};
    }
    const VecN c = p.center();
    std::vector<VecN> pts;
    for (std::size_t f = 0; f < p.facets().size(); ++f) {
        // The facet's hyperplane n.x = d becomes the dual vertex n / d.
        const Face& facet = p.facets()[f];
        std::vector<VecN> diffs;
        const VecN& origin = p.vertices[facet.vertices.front()];
        for (std::uint32_t v : facet.vertices) {
            diffs.push_back(p.vertices[v] - origin);
        }
        const std::vector<VecN> inPlane = orthonormalBasis(diffs);
        VecN normal = p.faceCenter(p.rank - 1, f) - c;
        for (const VecN& e : inPlane) {
            normal -= e * dot(e, normal);
        }
        const double d = length(normal);
        if (d <= 1e-12) {
            return {};
        }
        normal = normal / d;
        pts.push_back(normal / d);
    }
    return unitHull(std::move(pts));
}

std::optional<Polytope> byName(std::string_view spec) {
    spec = trim(spec);
    if (spec.empty()) {
        return std::nullopt;
    }
    // Products bind loosest: "triangle * square".
    if (const auto star = spec.find('*'); star != std::string_view::npos) {
        auto a = byName(spec.substr(0, star));
        auto b = byName(spec.substr(star + 1));
        if (!a || !b || a->dimension + b->dimension > static_cast<std::size_t>(kMaxDimension)) {
            return std::nullopt;
        }
        return product(*a, *b);
    }
    static const std::map<std::string_view, Polytope (*)(), std::less<>> named{
        {"triangle", [] { return polygon(3); }},
        {"square", [] { return polygon(4); }},
        {"pentagon", [] { return polygon(5); }},
        {"hexagon", [] { return polygon(6); }},
        {"octagon", [] { return polygon(8); }},
        {"tetrahedron", [] { return simplex(3); }},
        {"cube", [] { return hypercube(3); }},
        {"octahedron", [] { return orthoplex(3); }},
        {"icosahedron", icosahedron},
        {"dodecahedron", dodecahedron},
        {"5-cell", [] { return simplex(4); }},
        {"pentachoron", [] { return simplex(4); }},
        {"tesseract", [] { return hypercube(4); }},
        {"8-cell", [] { return hypercube(4); }},
        {"16-cell", [] { return orthoplex(4); }},
        {"24-cell", cell24},
        {"120-cell", cell120},
        {"600-cell", cell600},
        {"penteract", [] { return hypercube(5); }},
    };
    if (auto it = named.find(spec); it != named.end()) {
        return it->second();
    }
    const auto colon = spec.find(':');
    if (colon == std::string_view::npos) {
        return std::nullopt;
    }
    const std::string_view family = trim(spec.substr(0, colon));
    const std::string_view arg = trim(spec.substr(colon + 1));
    if (family == "prism" || family == "pyramid" || family == "dual") {
        auto base = byName(arg);
        if (!base || base->dimension >= static_cast<std::size_t>(kMaxDimension)) {
            return std::nullopt;
        }
        if (family == "prism") {
            return prism(*base, base->shortestEdge() > 0.0 ? base->shortestEdge() : 1.0);
        }
        if (family == "pyramid") {
            return pyramid(*base, base->circumradius() * 1.5);
        }
        auto d = dual(*base);
        return d.empty() ? std::nullopt : std::optional<Polytope>(std::move(d));
    }
    if (family == "duoprism") {
        const auto comma = arg.find(',');
        if (comma == std::string_view::npos) {
            return std::nullopt;
        }
        const auto p = parseInt(trim(arg.substr(0, comma)));
        const auto q = parseInt(trim(arg.substr(comma + 1)));
        if (!p || !q || *p < 3 || *q < 3 || *p > 64 || *q > 64) {
            return std::nullopt;
        }
        return duoprism(*p, *q);
    }
    const auto n = parseInt(arg);
    if (!n) {
        return std::nullopt;
    }
    if (family == "polygon" && *n >= 3 && *n <= 1024) {
        return polygon(*n);
    }
    if (*n < 1 || *n > kMaxDimension) {
        return std::nullopt;
    }
    if (family == "simplex") {
        return simplex(*n);
    }
    if (family == "cube" || family == "hypercube") {
        return hypercube(*n);
    }
    if (family == "orthoplex" || family == "cross") {
        return orthoplex(*n);
    }
    return std::nullopt;
}

std::shared_ptr<const Polytope> shared(std::string_view spec) {
    static std::mutex mutex;
    static std::map<std::string, std::shared_ptr<const Polytope>, std::less<>> cache;
    {
        const std::lock_guard lock(mutex);
        if (auto it = cache.find(spec); it != cache.end()) {
            return it->second;
        }
    }
    // Built outside the lock: the 120-cell takes a moment.
    std::shared_ptr<const Polytope> built;
    if (auto p = byName(spec)) {
        built = std::make_shared<const Polytope>(std::move(*p));
    }
    const std::lock_guard lock(mutex);
    return cache.emplace(std::string(spec), std::move(built)).first->second;
}

} // namespace splitter::ndim::shapes
