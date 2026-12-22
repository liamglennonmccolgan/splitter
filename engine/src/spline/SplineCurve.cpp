#include "splitter/spline/Spline.hpp"

#include <algorithm>
#include <cmath>

namespace splitter {

namespace {

/// Samples per curved segment. Straight segments need only their ends.
constexpr int kSteps = 32;
constexpr float kTiny = 1e-6f;

float bezier(const float (&v)[4], float t) {
    const float s = 1.0f - t;
    return s * s * s * v[0] + 3.0f * s * s * t * v[1] + 3.0f * s * t * t * v[2] + t * t * t * v[3];
}

float angleBetween(Vec3 a, Vec3 b) {
    return std::atan2(length(cross(a, b)), dot(a, b));
}

/// Any unit vector at right angles to `v`.
Vec3 perpendicular(Vec3 v) {
    const Vec3 axis = std::abs(v.y) < 0.9f ? kUp : kForward;
    return normalize(axis - v * dot(axis, v));
}

/// Turns `up` by the smallest rotation that takes `from` to `to`.
Vec3 transport(Vec3 up, Vec3 from, Vec3 to) {
    const Vec3 axis = cross(from, to);
    if (lengthSquared(axis) > kTiny * kTiny) {
        up = rotate(Quat::axisAngle(axis, angleBetween(from, to)), up);
    }
    const Vec3 flat = normalize(up - to * dot(to, up));
    return lengthSquared(flat) > 0.0f ? flat : perpendicular(to);
}

/// Per-point values blended along the path without overshooting: a steady
/// change stays steady, and a peak or dip sits exactly on its point.
template <typename Get, typename Set>
void blendValues(std::size_t points, std::size_t segments, bool closed, Get get, Set set) {
    const auto slopeAfter = [&](std::size_t i) { return get((i + 1) % points) - get(i); };
    const auto slopeAt = [&](std::size_t i) {
        const bool first = i == 0;
        const bool last = i + 1 == points;
        if (!closed && (first || last)) {
            return slopeAfter(first ? 0 : i - 1);
        }
        const float before = slopeAfter(first ? points - 1 : i - 1);
        const float after = slopeAfter(i);
        return before * after <= 0.0f ? 0.0f : 2.0f * before * after / (before + after);
    };
    for (std::size_t i = 0; i < segments; ++i) {
        const std::size_t next = (i + 1) % points;
        set(i, get(i), get(i) + slopeAt(i) / 3.0f, get(next) - slopeAt(next) / 3.0f, get(next));
    }
}

} // namespace

SplineCurve::SplineCurve(const Spline& spline, const Mat4& transform) {
    const std::size_t n = spline.points.size();
    if (n == 0) {
        return;
    }
    m_closed = spline.closed && n > 1;
    const std::size_t segments = m_closed ? n : n - 1;
    if (segments == 0) {
        SplineSample only;
        only.position = transformPoint(transform, spline.points[0]);
        only.direction = normalize(transformDirection(transform, kForward));
        only.up = transport(normalize(transformDirection(transform, kUp)), only.direction,
                            only.direction);
        only.width = spline::width(spline, 0);
        m_samples.push_back(only);
        return;
    }
    m_segments.resize(segments);
    for (std::size_t i = 0; i < segments; ++i) {
        const std::size_t next = (i + 1) % n;
        Segment& seg = m_segments[i];
        const Vec3 p0 = spline.points[i];
        const Vec3 p3 = spline.points[next];
        seg.p0 = transformPoint(transform, p0);
        seg.p1 = transformPoint(transform, p0 + spline::handles(spline, i).out);
        seg.p2 = transformPoint(transform, p3 + spline::handles(spline, next).in);
        seg.p3 = transformPoint(transform, p3);
    }
    blendValues(
        n, segments, m_closed, [&](std::size_t i) { return spline::roll(spline, i); },
        [&](std::size_t i, float a, float b, float c, float d) {
            float* v = m_segments[i].roll;
            v[0] = a, v[1] = b, v[2] = c, v[3] = d;
        });
    blendValues(
        n, segments, m_closed, [&](std::size_t i) { return spline::width(spline, i); },
        [&](std::size_t i, float a, float b, float c, float d) {
            float* v = m_segments[i].width;
            v[0] = a, v[1] = b, v[2] = c, v[3] = d;
        });

    float along = 0.0f;
    for (std::size_t i = 0; i < segments; ++i) {
        Segment& seg = m_segments[i];
        // Straight, evenly paced, and of constant lean and width?
        const Vec3 third = (seg.p3 - seg.p0) / 3.0f;
        const float tolerance = 1e-4f * splitter::length(third);
        const auto constant = [](const float(&v)[4]) {
            return v[0] == v[1] && v[1] == v[2] && v[2] == v[3];
        };
        const bool simple = splitter::length(seg.p1 - seg.p0 - third) <= tolerance &&
                            splitter::length(seg.p3 - seg.p2 - third) <= tolerance &&
                            constant(seg.roll) && constant(seg.width);
        const int steps = simple ? 1 : kSteps;
        seg.firstSample = m_samples.size();
        for (int k = 0; k <= steps; ++k) {
            SplineSample s = evaluate(i, static_cast<float>(k) / static_cast<float>(steps));
            if (k > 0) {
                along += distance(m_samples.back().position, s.position);
            }
            s.distance = along;
            m_samples.push_back(s);
        }
        seg.lastSample = m_samples.size() - 1;
    }
    Vec3 up = normalize(transformDirection(transform, kUp));
    if (lengthSquared(up) == 0.0f) {
        up = kUp;
    }
    buildFrames(up, spline.frame == "free");
}

SplineSample SplineCurve::evaluate(std::size_t segment, float t) const {
    const Segment& s = m_segments[segment];
    const Vec3 ab = lerp(s.p0, s.p1, t);
    const Vec3 bc = lerp(s.p1, s.p2, t);
    const Vec3 cd = lerp(s.p2, s.p3, t);
    const Vec3 abc = lerp(ab, bc, t);
    const Vec3 bcd = lerp(bc, cd, t);
    SplineSample out;
    out.position = lerp(abc, bcd, t);
    Vec3 direction = bcd - abc;
    const float size = distance(s.p0, s.p3) + distance(s.p0, s.p1) + distance(s.p2, s.p3);
    if (splitter::length(direction) <= 1e-5f * size) {
        // A handle of no length: the path still leaves toward the next one.
        direction = t < 0.5f ? s.p2 - s.p0 : s.p3 - s.p1;
        if (splitter::length(direction) <= 1e-5f * size) {
            direction = s.p3 - s.p0;
        }
    }
    direction = normalize(direction);
    out.direction = lengthSquared(direction) > 0.0f ? direction : kForward;
    out.width = bezier(s.width, t);
    out.parameter = static_cast<float>(segment) + t;
    return out;
}

void SplineCurve::buildFrames(Vec3 worldUp, bool free) {
    // 1. Unleaned up vectors.
    Vec3 up = worldUp;
    Vec3 previous = m_samples.front().direction;
    for (std::size_t i = 0; i < m_samples.size(); ++i) {
        SplineSample& s = m_samples[i];
        up = transport(up, previous, s.direction);
        if (!free || i == 0) {
            const Vec3 flat = worldUp - s.direction * dot(worldUp, s.direction);
            if (splitter::length(flat) > 0.02f) { // else running straight up: keep the last one
                up = normalize(flat);
            }
        }
        s.up = up;
        previous = s.direction;
    }
    // 2. A closed path that never twists may come back leaning. Spread the
    // difference along the whole way round, so the ends meet.
    const float total = length();
    if (free && m_closed && total > 0.0f) {
        const SplineSample& first = m_samples.front();
        const Vec3 end = transport(up, previous, first.direction);
        const float twist =
            std::atan2(dot(cross(end, first.up), first.direction), dot(end, first.up));
        for (SplineSample& s : m_samples) {
            s.up = rotate(Quat::axisAngle(s.direction, twist * s.distance / total), s.up);
        }
    }
    // 3. Leaning.
    for (std::size_t i = 0; i < m_segments.size(); ++i) {
        const Segment& seg = m_segments[i];
        for (std::size_t k = seg.firstSample; k <= seg.lastSample; ++k) {
            SplineSample& s = m_samples[k];
            const float roll = bezier(seg.roll, s.parameter - static_cast<float>(i));
            if (roll != 0.0f) {
                s.up = rotate(Quat::axisAngle(s.direction, roll), s.up);
            }
        }
    }
}

SplineSample SplineCurve::between(std::size_t sample, float fraction) const {
    const SplineSample& a = m_samples[sample];
    const SplineSample& b = m_samples[sample + 1];
    const auto segment = std::min(static_cast<std::size_t>(a.parameter), m_segments.size() - 1);
    const float t = lerp(a.parameter, b.parameter, fraction) - static_cast<float>(segment);
    SplineSample s = evaluate(segment, clamp(t, 0.0f, 1.0f));
    s.distance = lerp(a.distance, b.distance, fraction);
    s.up = transport(lerp(a.up, b.up, fraction), s.direction, s.direction);
    return s;
}

float SplineCurve::wrap(float distance) const {
    const float total = length();
    if (total <= 0.0f || !std::isfinite(distance)) {
        return 0.0f;
    }
    if (!m_closed) {
        return clamp(distance, 0.0f, total);
    }
    const float d = std::fmod(distance, total);
    return d < 0.0f ? std::min(d + total, total) : d;
}

SplineSample SplineCurve::at(float distance) const {
    if (m_samples.empty()) {
        return {};
    }
    const float d = wrap(distance);
    const auto after =
        std::upper_bound(m_samples.begin(), m_samples.end(), d,
                         [](float value, const SplineSample& s) { return value < s.distance; });
    if (after == m_samples.end()) {
        return m_samples.back();
    }
    if (after == m_samples.begin()) {
        return m_samples.front();
    }
    const auto i = static_cast<std::size_t>(after - m_samples.begin()) - 1;
    const float step = m_samples[i + 1].distance - m_samples[i].distance;
    return between(i, (d - m_samples[i].distance) / step);
}

SplineSample SplineCurve::atParameter(float parameter) const {
    if (m_segments.empty()) {
        return at(0.0f);
    }
    const auto count = static_cast<float>(m_segments.size());
    float p = std::isfinite(parameter) ? parameter : 0.0f;
    if (m_closed) {
        p = std::fmod(p, count);
        p = p < 0.0f ? p + count : p;
    }
    p = clamp(p, 0.0f, count);
    const Segment& seg = m_segments[std::min(static_cast<std::size_t>(p), m_segments.size() - 1)];
    std::size_t i = seg.firstSample;
    while (i + 1 < seg.lastSample && m_samples[i + 1].parameter <= p) {
        ++i;
    }
    const float step = m_samples[i + 1].parameter - m_samples[i].parameter;
    return between(i, clamp((p - m_samples[i].parameter) / step, 0.0f, 1.0f));
}

float SplineCurve::distanceOfPoint(std::size_t index) const {
    if (index < m_segments.size()) {
        return m_samples[m_segments[index].firstSample].distance;
    }
    return length();
}

float SplineCurve::nearest(Vec3 point) const {
    if (m_segments.empty()) {
        return 0.0f;
    }
    float best = 1e30f;
    float low = 0.0f;
    float high = 0.0f;
    for (std::size_t i = 0; i + 1 < m_samples.size(); ++i) {
        const Vec3 a = m_samples[i].position;
        const Vec3 ab = m_samples[i + 1].position - a;
        const float size = lengthSquared(ab);
        const float t = size > 0.0f ? clamp(dot(point - a, ab) / size, 0.0f, 1.0f) : 0.0f;
        const float d = lengthSquared(a + ab * t - point);
        if (d < best) {
            best = d;
            low = m_samples[i].distance;
            high = m_samples[i + 1].distance;
        }
    }
    // Close in on it along the curve itself. Not at() at the very end of a
    // closed path, which is its start again.
    const float end = m_closed ? std::nextafter(length(), 0.0f) : length();
    for (int i = 0; i < 24; ++i) {
        const float a = lerp(low, high, 1.0f / 3.0f);
        const float b = lerp(low, high, 2.0f / 3.0f);
        if (lengthSquared(at(std::min(a, end)).position - point) <
            lengthSquared(at(std::min(b, end)).position - point)) {
            high = b;
        } else {
            low = a;
        }
    }
    // The bracket never quite closes on an end of the path, so try both too.
    float result = std::min((low + high) * 0.5f, end);
    for (const float d : {0.0f, end}) {
        if (lengthSquared(at(d).position - point) <= lengthSquared(at(result).position - point)) {
            result = d;
        }
    }
    return result;
}

std::vector<SplineSample> SplineCurve::reduced(float maxAngle) const {
    std::vector<SplineSample> kept;
    const float limit = std::max(maxAngle, 0.002f);
    const auto differs = [&](const SplineSample& a, const SplineSample& b) {
        return angleBetween(a.direction, b.direction) > limit || angleBetween(a.up, b.up) > limit ||
               std::abs(a.width - b.width) > 0.05f * std::max(std::abs(a.width), 0.01f);
    };
    for (std::size_t i = 0; i < m_samples.size(); ++i) {
        const SplineSample& s = m_samples[i];
        const bool ends = i == 0 || i + 1 == m_samples.size();
        if (!ends) {
            const SplineSample& last = kept.back();
            const SplineSample& next = m_samples[i + 1];
            if (s.distance == last.distance && angleBetween(last.direction, s.direction) < 0.01f &&
                angleBetween(last.up, s.up) < 0.01f) {
                continue; // the same place again, where two smooth segments meet
            }
            const bool corner =
                next.distance == s.distance
                    ? angleBetween(s.direction, next.direction) >= 0.01f
                    : s.distance == m_samples[i - 1].distance &&
                          angleBetween(s.direction, m_samples[i - 1].direction) >= 0.01f;
            if (!corner && !differs(last, next)) {
                continue;
            }
        }
        kept.push_back(s);
    }
    return kept;
}

} // namespace splitter
