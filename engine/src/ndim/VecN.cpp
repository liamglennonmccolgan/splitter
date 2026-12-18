#include "splitter/ndim/VecN.hpp"

#include <algorithm>
#include <cmath>

namespace splitter::ndim {

VecN VecN::axis(std::size_t dimension, std::size_t axisIndex) {
    VecN v(dimension);
    if (axisIndex < dimension) {
        v[axisIndex] = 1.0;
    }
    return v;
}

VecN& VecN::operator+=(const VecN& o) {
    for (std::size_t i = 0; i < m_c.size() && i < o.size(); ++i) {
        m_c[i] += o[i];
    }
    return *this;
}

VecN& VecN::operator-=(const VecN& o) {
    for (std::size_t i = 0; i < m_c.size() && i < o.size(); ++i) {
        m_c[i] -= o[i];
    }
    return *this;
}

VecN& VecN::operator*=(double s) {
    for (double& c : m_c) {
        c *= s;
    }
    return *this;
}

VecN VecN::resized(std::size_t dimension) const {
    VecN r(dimension);
    for (std::size_t i = 0; i < dimension && i < m_c.size(); ++i) {
        r[i] = m_c[i];
    }
    return r;
}

double dot(const VecN& a, const VecN& b) {
    double sum = 0.0;
    const std::size_t n = std::min(a.size(), b.size());
    for (std::size_t i = 0; i < n; ++i) {
        sum += a[i] * b[i];
    }
    return sum;
}

double lengthSquared(const VecN& v) {
    return dot(v, v);
}

double length(const VecN& v) {
    return std::sqrt(dot(v, v));
}

double distance(const VecN& a, const VecN& b) {
    return length(a - b);
}

VecN normalize(const VecN& v) {
    const double len = length(v);
    return len > 1e-300 ? v / len : v;
}

VecN centroid(const std::vector<VecN>& points) {
    if (points.empty()) {
        return {};
    }
    VecN sum(points.front().size());
    for (const VecN& p : points) {
        sum += p;
    }
    return sum / static_cast<double>(points.size());
}

MatN::MatN(std::size_t dimension) : m_n(dimension), m_m(dimension * dimension, 0.0) {
    for (std::size_t i = 0; i < dimension; ++i) {
        at(i, i) = 1.0;
    }
}

MatN MatN::planeRotation(std::size_t dimension, std::size_t a, std::size_t b, double radians) {
    MatN m(dimension);
    if (a >= dimension || b >= dimension || a == b) {
        return m;
    }
    const double c = std::cos(radians);
    const double s = std::sin(radians);
    // Axis a turns toward axis b: e_a -> c e_a + s e_b.
    m.at(a, a) = c;
    m.at(b, a) = s;
    m.at(a, b) = -s;
    m.at(b, b) = c;
    return m;
}

MatN MatN::rotationInPlane(const VecN& u, const VecN& v, double radians) {
    // R = I + (cos - 1)(u u^T + v v^T) + sin (v u^T - u v^T)
    const std::size_t n = u.size();
    MatN m(n);
    const double c = std::cos(radians) - 1.0;
    const double s = std::sin(radians);
    for (std::size_t r = 0; r < n; ++r) {
        for (std::size_t col = 0; col < n; ++col) {
            m.at(r, col) +=
                c * (u[r] * u[col] + v[r] * v[col]) + s * (v[r] * u[col] - u[r] * v[col]);
        }
    }
    return m;
}

MatN MatN::rotationBetween(const VecN& from, const VecN& to) {
    const std::size_t n = from.size();
    const double c = std::clamp(dot(from, to), -1.0, 1.0);
    VecN perp = to - from * c;
    double len = length(perp);
    if (len < 1e-12) {
        if (c > 0.0) {
            return MatN(n);
        }
        // Opposite: turn half way round in any plane containing `from`.
        for (std::size_t axisIndex = 0; axisIndex < n; ++axisIndex) {
            perp = VecN::axis(n, axisIndex);
            perp -= from * dot(from, perp);
            len = length(perp);
            if (len > 1e-6) {
                break;
            }
        }
        return rotationInPlane(from, perp / len, std::acos(-1.0));
    }
    return rotationInPlane(from, perp / len, std::acos(c));
}

MatN MatN::scaling(std::size_t dimension, double s) {
    MatN m(dimension);
    for (std::size_t i = 0; i < dimension; ++i) {
        m.at(i, i) = s;
    }
    return m;
}

VecN MatN::column(std::size_t col) const {
    VecN v(m_n);
    for (std::size_t r = 0; r < m_n; ++r) {
        v[r] = at(r, col);
    }
    return v;
}

VecN MatN::row(std::size_t r) const {
    VecN v(m_n);
    for (std::size_t c = 0; c < m_n; ++c) {
        v[c] = at(r, c);
    }
    return v;
}

MatN operator*(const MatN& a, const MatN& b) {
    const std::size_t n = a.m_n;
    MatN m;
    m.m_n = n;
    m.m_m.assign(n * n, 0.0);
    for (std::size_t r = 0; r < n; ++r) {
        for (std::size_t k = 0; k < n; ++k) {
            const double ark = a.at(r, k);
            if (ark == 0.0) {
                continue;
            }
            for (std::size_t c = 0; c < n; ++c) {
                m.at(r, c) += ark * b.at(k, c);
            }
        }
    }
    return m;
}

VecN operator*(const MatN& m, const VecN& v) {
    const std::size_t n = m.m_n;
    VecN r(n);
    for (std::size_t row = 0; row < n; ++row) {
        double sum = 0.0;
        for (std::size_t c = 0; c < n && c < v.size(); ++c) {
            sum += m.at(row, c) * v[c];
        }
        r[row] = sum;
    }
    return r;
}

MatN MatN::transposed() const {
    MatN t(m_n);
    for (std::size_t r = 0; r < m_n; ++r) {
        for (std::size_t c = 0; c < m_n; ++c) {
            t.at(c, r) = at(r, c);
        }
    }
    return t;
}

MatN MatN::orthonormalized() const {
    MatN out(m_n);
    std::vector<VecN> done;
    for (std::size_t c = 0; c < m_n; ++c) {
        VecN v = column(c);
        for (const VecN& d : done) {
            v -= d * dot(d, v);
        }
        v = normalize(v);
        done.push_back(v);
        for (std::size_t r = 0; r < m_n; ++r) {
            out.at(r, c) = v[r];
        }
    }
    return out;
}

double MatN::determinant() const {
    std::vector<double> a = m_m;
    const std::size_t n = m_n;
    double det = 1.0;
    for (std::size_t col = 0; col < n; ++col) {
        std::size_t pivot = col;
        for (std::size_t r = col + 1; r < n; ++r) {
            if (std::abs(a[r * n + col]) > std::abs(a[pivot * n + col])) {
                pivot = r;
            }
        }
        if (std::abs(a[pivot * n + col]) < 1e-300) {
            return 0.0;
        }
        if (pivot != col) {
            for (std::size_t c = 0; c < n; ++c) {
                std::swap(a[pivot * n + c], a[col * n + c]);
            }
            det = -det;
        }
        det *= a[col * n + col];
        for (std::size_t r = col + 1; r < n; ++r) {
            const double f = a[r * n + col] / a[col * n + col];
            for (std::size_t c = col; c < n; ++c) {
                a[r * n + c] -= f * a[col * n + c];
            }
        }
    }
    return det;
}

namespace {
constexpr std::string_view kAxisLetters = "xyzwvutsrq";
} // namespace

std::string axisName(std::size_t axisIndex) {
    if (axisIndex < kAxisLetters.size()) {
        return std::string(1, kAxisLetters[axisIndex]);
    }
    return "a" + std::to_string(axisIndex);
}

std::optional<std::size_t> parseAxis(std::string_view name) {
    if (name.size() == 1) {
        const auto pos = kAxisLetters.find(name[0]);
        if (pos != std::string_view::npos) {
            return pos;
        }
        return std::nullopt;
    }
    if (name.size() > 1 && name[0] == 'a') {
        std::size_t value = 0;
        for (char ch : name.substr(1)) {
            if (ch < '0' || ch > '9') {
                return std::nullopt;
            }
            value = value * 10 + static_cast<std::size_t>(ch - '0');
        }
        return value;
    }
    return std::nullopt;
}

std::optional<std::pair<std::size_t, std::size_t>> parsePlane(std::string_view name) {
    // Two letters ("xw"), or two names joined by a comma ("x,a11").
    if (const auto comma = name.find(','); comma != std::string_view::npos) {
        const auto a = parseAxis(name.substr(0, comma));
        const auto b = parseAxis(name.substr(comma + 1));
        if (a && b && *a != *b) {
            return std::pair{*a, *b};
        }
        return std::nullopt;
    }
    if (name.size() == 2) {
        const auto a = parseAxis(name.substr(0, 1));
        const auto b = parseAxis(name.substr(1, 1));
        if (a && b && *a != *b) {
            return std::pair{*a, *b};
        }
    }
    return std::nullopt;
}

std::pair<std::size_t, std::size_t> planeAxes(std::size_t dimension, std::size_t index) {
    for (std::size_t a = 0; a < dimension; ++a) {
        for (std::size_t b = a + 1; b < dimension; ++b) {
            if (index == 0) {
                return {a, b};
            }
            --index;
        }
    }
    return {0, 1};
}

MatN rotationFromAngles(std::size_t dimension, const std::vector<float>& angles) {
    MatN m(dimension);
    const std::size_t planes = std::min(angles.size(), planeCount(dimension));
    for (std::size_t i = 0; i < planes; ++i) {
        if (angles[i] != 0.0f) {
            const auto [a, b] = planeAxes(dimension, i);
            m = MatN::planeRotation(dimension, a, b, static_cast<double>(angles[i])) * m;
        }
    }
    return m;
}

std::vector<VecN> orthonormalBasis(const std::vector<VecN>& vectors, double epsilon) {
    std::vector<VecN> basis;
    for (const VecN& input : vectors) {
        VecN v = input;
        // Twice for numerical stability.
        for (int pass = 0; pass < 2; ++pass) {
            for (const VecN& b : basis) {
                v -= b * dot(b, v);
            }
        }
        const double len = length(v);
        if (len > epsilon) {
            basis.push_back(v / len);
        }
    }
    return basis;
}

} // namespace splitter::ndim
