#pragma once
// Splines: smooth paths through a list of points, for roads, rails, fences,
// moving platforms, patrols, and camera moves, in 2D and 3D.
//
// Spline is the component (plain data, edited in the scene view or in JSON).
// SplineCurve is the path worked out from it, measured by distance along the
// path in meters, which is what everything that uses a spline asks for.

#include "splitter/core/Math3D.hpp"
#include "splitter/ecs/Entity.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace splitter {

class ComponentRegistry;
class World;

/// A path through `points`, which are relative to the entity's transform
/// (Transform2D, using x and y, or Transform3D). The per-point lists may be
/// shorter than `points`: missing entries take the default given below.
struct Spline {
    std::vector<Vec3> points;
    /// Joins the last point back to the first.
    bool closed = false;
    /// How the path passes through its points:
    /// "smooth": curves through, with handles worked out from the neighbors.
    /// "corner": turns sharply; between two corners the path is straight.
    /// "bezier": follows the handles in `handlesIn` and `handlesOut`.
    std::string mode = "smooth";
    /// Overrides `mode` for single points ("" keeps it).
    std::vector<std::string> modes;
    /// Bezier handles, relative to their point: where the path arrives from
    /// and where it leaves toward. Only used by "bezier" points. Default 0.
    std::vector<Vec3> handlesIn;
    std::vector<Vec3> handlesOut;
    /// Leans the path sideways at each point, to the right for positive angles
    /// (banked roads, corkscrews). Degrees in data files. Default 0.
    std::vector<float> rolls;
    /// Multiplies the width of what is built along the path. Default 1.
    std::vector<float> widths;
    /// What counts as "up" along the path: "level" stays as upright as it can
    /// (roads, fences); "free" never twists, so it can loop upside down
    /// (tubes, roller coasters). Only matters in 3D.
    std::string frame = "level";

    friend bool operator==(const Spline&, const Spline&) = default;
};

/// Moves the entity along a spline. Its transform is set every step, so any
/// entity can ride one: a camera, a kinematic platform, a light, a sound.
struct SplineFollower {
    /// Name of the entity with the Spline, looked for among this entity's
    /// siblings first, so a prefab can carry its own path. Empty uses the
    /// nearest parent that has a Spline.
    std::string spline;
    /// Meters per second along the path. Negative goes backwards while still
    /// facing the way the path runs (a reversing train).
    float speed = 2.0f;
    /// Where it is, in meters from the start.
    float distance = 0.0f;
    /// At the end: "loop" starts over, "pingpong" turns back, "once" stops.
    std::string mode = "loop";
    bool playing = true;
    /// Travels toward the start, facing that way. "pingpong" flips it.
    bool reverse = false;
    /// Turns the entity along the path: its forward (-Z) in 3D, its +X in 2D.
    bool orient = true;
    /// Moves it off the path, along its own axes when facing down the path.
    Vec3 offset;
};

/// Registers Spline and SplineFollower.
void registerSplineComponents(ComponentRegistry& registry);

/// A place on a path.
struct SplineSample {
    Vec3 position;
    /// Unit vectors: the way the path runs, and its up side.
    Vec3 direction = kForward;
    Vec3 up = kUp;
    /// The spline's `widths`, blended between points.
    float width = 1.0f;
    /// Meters from the start.
    float distance = 0.0f;
    /// Position among the points: 1.5 is half way (in curve terms) from the
    /// second point to the third.
    float parameter = 0.0f;

    [[nodiscard]] Vec3 right() const { return cross(direction, up); }
    /// Turns -Z along the path and +Y to its up side.
    [[nodiscard]] Quat rotation() const { return Quat::lookRotation(direction, up); }
};

/// The path a Spline describes, optionally moved by a matrix, measured by
/// distance. Building one costs a few microseconds per point; asking it
/// questions is cheap.
class SplineCurve {
public:
    SplineCurve() = default;
    explicit SplineCurve(const Spline& spline, const Mat4& transform = Mat4::identity());

    /// True without any points.
    [[nodiscard]] bool empty() const { return m_samples.empty(); }
    [[nodiscard]] bool closed() const { return m_closed; }
    /// Meters from start to end (once around, for a closed path).
    [[nodiscard]] float length() const {
        return m_samples.empty() ? 0.0f : m_samples.back().distance;
    }
    /// Stretches between points: one less than the points, or as many if closed.
    [[nodiscard]] std::size_t segmentCount() const { return m_segments.size(); }

    /// The path `distance` meters from the start. Closed paths wrap around;
    /// open ones stop at their ends.
    [[nodiscard]] SplineSample at(float distance) const;
    /// The path at SplineSample::parameter.
    [[nodiscard]] SplineSample atParameter(float parameter) const;
    /// How far along the path a point is.
    [[nodiscard]] float distanceOfPoint(std::size_t index) const;
    /// How far along the path its closest place to `point` is.
    [[nodiscard]] float nearest(Vec3 point) const;
    /// `distance` wrapped into a closed path or clamped to an open one.
    [[nodiscard]] float wrap(float distance) const;

    /// Places along the path, dense enough that straight lines between them
    /// look curved. A sharp corner appears twice, once for each direction.
    [[nodiscard]] const std::vector<SplineSample>& samples() const { return m_samples; }
    /// The samples needed so the path turns, leans, or widens only a little
    /// (`maxAngle` radians, 5% of the width) from one to the next. Keeps the ends
    /// and every corner.
    [[nodiscard]] std::vector<SplineSample> reduced(float maxAngle) const;

private:
    struct Segment {
        Vec3 p0, p1, p2, p3; // cubic Bezier
        float roll[4] = {};  // cubic Bezier values
        float width[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        std::size_t firstSample = 0;
        std::size_t lastSample = 0;
    };
    [[nodiscard]] SplineSample evaluate(std::size_t segment, float t) const;
    [[nodiscard]] SplineSample between(std::size_t sample, float fraction) const;
    void buildFrames(Vec3 up, bool free);

    bool m_closed = false;
    std::vector<Segment> m_segments;
    std::vector<SplineSample> m_samples;
};

/// The entity whose Spline `user` means by `name` (see SplineFollower::spline):
/// with an empty name, `user` itself or its nearest parent that has one;
/// otherwise a sibling or child of that name, then any entity. kNullEntity if
/// there is none.
[[nodiscard]] Entity findSpline(World& world, Entity user, std::string_view name);

/// The spline `user` means by `name`, in the space of `user`'s own transform:
/// what is built from it then moves with `user`. nullopt if there is none.
[[nodiscard]] std::optional<SplineCurve> localSplineCurve(World& world, Entity user,
                                                          std::string_view name);

/// Changing a Spline while keeping its per-point lists in step. The editor
/// uses these; games can too.
namespace spline {

enum class PointMode { Smooth, Corner, Bezier };

[[nodiscard]] PointMode pointMode(const Spline& spline, std::size_t index);
/// Turning a point into "bezier" gives it the handles it already had, so the
/// path does not move.
void setPointMode(Spline& spline, std::size_t index, PointMode mode);

struct Handles {
    Vec3 in;
    Vec3 out;
};
/// The handles in effect at a point, given or worked out.
[[nodiscard]] Handles handles(const Spline& spline, std::size_t index);
/// Sets a "bezier" point's handles.
void setHandles(Spline& spline, std::size_t index, Handles handles);

[[nodiscard]] float roll(const Spline& spline, std::size_t index);
void setRoll(Spline& spline, std::size_t index, float radians);
[[nodiscard]] float width(const Spline& spline, std::size_t index);
void setWidth(Spline& spline, std::size_t index, float width);

/// Adds a point so that it becomes number `index` (at most the point count).
void insertPoint(Spline& spline, std::size_t index, Vec3 position);
/// Adds a point on the path itself at a curve parameter (see
/// SplineSample::parameter) and returns its index. Beside a "bezier" point the
/// path keeps its exact shape.
std::size_t splitAt(Spline& spline, float parameter);
void removePoint(Spline& spline, std::size_t index);
/// Swaps start and end, keeping the path's shape.
void reverse(Spline& spline);

} // namespace spline

} // namespace splitter
