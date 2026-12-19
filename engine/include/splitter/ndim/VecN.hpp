#pragma once
// Vectors and matrices of any dimension, for N-dimensional geometry.
//
// Everything here is double precision: shapes such as the 600-cell are built
// from irrational coordinates and their faces are found by comparing dot
// products, which float rounding would blur. Results are turned into floats
// only when they reach the 3D world (Vec3, Mat4).
//
// Axes are numbered from 0 and named x, y, z, w, v, u, t, s, r, q in data
// files and Lua, so "xw" is the plane of axes 0 and 3.

#include <cstddef>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace splitter::ndim {

/// A point or direction in N dimensions.
class VecN {
public:
    VecN() = default;
    explicit VecN(std::size_t dimension, double fill = 0.0) : m_c(dimension, fill) {}
    VecN(std::initializer_list<double> values) : m_c(values) {}
    explicit VecN(std::vector<double> values) : m_c(std::move(values)) {}

    /// A unit vector along `axis`.
    static VecN axis(std::size_t dimension, std::size_t axis);

    [[nodiscard]] std::size_t size() const { return m_c.size(); }
    double& operator[](std::size_t i) { return m_c[i]; }
    double operator[](std::size_t i) const { return m_c[i]; }
    [[nodiscard]] const std::vector<double>& values() const { return m_c; }

    VecN& operator+=(const VecN& o);
    VecN& operator-=(const VecN& o);
    VecN& operator*=(double s);
    friend VecN operator+(VecN a, const VecN& b) { return a += b; }
    friend VecN operator-(VecN a, const VecN& b) { return a -= b; }
    friend VecN operator-(VecN a) { return a *= -1.0; }
    friend VecN operator*(VecN a, double s) { return a *= s; }
    friend VecN operator*(double s, VecN a) { return a *= s; }
    friend VecN operator/(VecN a, double s) { return a *= 1.0 / s; }
    friend bool operator==(const VecN&, const VecN&) = default;

    /// This vector with its dimension changed: extra axes are 0, missing ones dropped.
    [[nodiscard]] VecN resized(std::size_t dimension) const;

private:
    std::vector<double> m_c;
};

double dot(const VecN& a, const VecN& b);
double length(const VecN& v);
double lengthSquared(const VecN& v);
double distance(const VecN& a, const VecN& b);
/// `v` scaled to length 1, or `v` itself if it is (nearly) zero.
VecN normalize(const VecN& v);
/// The mean of the points (empty points give an empty vector).
VecN centroid(const std::vector<VecN>& points);

/// A square matrix, row-major, multiplying column vectors (`m * v`).
class MatN {
public:
    MatN() = default;
    /// The identity matrix.
    explicit MatN(std::size_t dimension);

    static MatN identity(std::size_t dimension) { return MatN(dimension); }
    /// A rotation by `radians` in the plane of axes `a` and `b`: it turns axis
    /// `a` toward axis `b`. In 3D, plane (x, y) is a turn around z.
    static MatN planeRotation(std::size_t dimension, std::size_t a, std::size_t b, double radians);
    /// The rotation in the plane of two unit vectors `u` and `v` (which must be
    /// perpendicular) that turns `u` toward `v` by `radians`. It leaves every
    /// direction perpendicular to both unchanged.
    static MatN rotationInPlane(const VecN& u, const VecN& v, double radians);
    /// The smallest rotation that turns unit vector `from` onto unit vector `to`.
    static MatN rotationBetween(const VecN& from, const VecN& to);
    static MatN scaling(std::size_t dimension, double s);

    [[nodiscard]] std::size_t size() const { return m_n; }
    double& at(std::size_t row, std::size_t col) { return m_m[row * m_n + col]; }
    [[nodiscard]] double at(std::size_t row, std::size_t col) const { return m_m[row * m_n + col]; }
    [[nodiscard]] VecN column(std::size_t col) const;
    [[nodiscard]] VecN row(std::size_t row) const;

    friend MatN operator*(const MatN& a, const MatN& b);
    friend VecN operator*(const MatN& m, const VecN& v);
    friend bool operator==(const MatN&, const MatN&) = default;

    [[nodiscard]] MatN transposed() const;
    /// Gram-Schmidt on the columns, removing the drift that builds up when
    /// many small rotations are multiplied together.
    [[nodiscard]] MatN orthonormalized() const;
    [[nodiscard]] double determinant() const;

private:
    std::size_t m_n = 0;
    std::vector<double> m_m;
};

/// The name of an axis ("x", "y", "z", "w", "v", ...); "a10" and so on past
/// the tenth axis.
std::string axisName(std::size_t axis);
/// Parses an axis name; nullopt if it is not one.
std::optional<std::size_t> parseAxis(std::string_view name);
/// Parses a plane name such as "xw" or "yz" into its two axes.
std::optional<std::pair<std::size_t, std::size_t>> parsePlane(std::string_view name);

/// The number of rotation planes in `dimension` dimensions: n(n-1)/2.
constexpr std::size_t planeCount(std::size_t dimension) {
    return dimension * (dimension - 1) / 2;
}
/// The axes of plane `index` in the standard order xy, xz, xw, ..., yz, yw, ...,
/// zw, ... (pairs a < b in lexicographic order).
std::pair<std::size_t, std::size_t> planeAxes(std::size_t dimension, std::size_t index);
/// Composes plane rotations in the standard order: `angles[i]` radians in
/// plane `planeAxes(dimension, i)`. Missing angles are 0, extra ones ignored.
MatN rotationFromAngles(std::size_t dimension, const std::vector<float>& angles);

/// Orthonormal basis of the space spanned by `vectors` (Gram-Schmidt with a
/// tolerance, so nearly dependent vectors are dropped).
std::vector<VecN> orthonormalBasis(const std::vector<VecN>& vectors, double epsilon = 1e-9);

} // namespace splitter::ndim
