#include "splitter/fluid/WaterGrid.hpp"

#include "splitter/core/Parallel.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace splitter {

namespace {

/// Most substeps per step. Deeper water than that allows has slower waves.
constexpr int kMaxSubsteps = 6;
/// Share of a column that waves may cross in one substep.
constexpr float kReach = 0.45f;
/// Rows per piece of a parallel loop.
constexpr std::size_t kRows = 16;

float mix(float a, float b, float t) {
    return a + (b - a) * t;
}

/// The two grid lines around a coordinate, and how far it is between them.
struct Between {
    int a;
    int b;
    float t;
};

Between between(float at, int count) {
    at = std::clamp(at, 0.0f, static_cast<float>(count - 1));
    const int a = std::min(static_cast<int>(at), count - 1);
    return {a, std::min(a + 1, count - 1), at - static_cast<float>(a)};
}

} // namespace

void WaterGrid::resize(int cellsX, int cellsZ, float cellSize, float ground) {
    m_x = std::max(cellsX, 1);
    m_z = std::max(cellsZ, 1);
    m_cellSize = std::max(cellSize, 1e-3f);
    const std::size_t cells = static_cast<std::size_t>(m_x) * static_cast<std::size_t>(m_z);
    m_ground.assign(cells, ground);
    m_depth.assign(cells, 0.0f);
    m_displaced.assign(cells, 0.0f);
    m_displaceTo.assign(cells, 0.0f);
    m_share.assign(cells, 1.0f);
    m_depthBefore.assign(cells, 0.0f);
    m_flowX.assign(cells + static_cast<std::size_t>(m_z), 0.0f);
    m_flowZ.assign(cells + static_cast<std::size_t>(m_x), 0.0f);
    m_nextX = m_flowX;
    m_nextZ = m_flowZ;
    m_quietSteps = 0;
    ++m_revision;
}

void WaterGrid::fillTo(float height) {
    for (std::size_t c = 0; c < m_depth.size(); ++c) {
        m_depth[c] = std::max(height - m_ground[c], 0.0f);
    }
    wake();
    ++m_revision;
}

void WaterGrid::setGround(std::size_t cell, float height) {
    if (std::abs(m_ground[cell] - height) > 1e-3f * m_cellSize) {
        m_ground[cell] = height;
        wake();
    }
}

void WaterGrid::setDepth(std::size_t cell, float depth) {
    m_depth[cell] = std::max(depth, 0.0f);
    wake();
}

void WaterGrid::lift(float height) {
    for (float& ground : m_ground) {
        ground += height;
    }
    ++m_revision;
}

float WaterGrid::flowX(std::size_t cell) const {
    const auto z = static_cast<int>(cell / static_cast<std::size_t>(m_x));
    const auto x = static_cast<int>(cell % static_cast<std::size_t>(m_x));
    return 0.5f * (m_flowX[faceX(x, z)] + m_flowX[faceX(x + 1, z)]);
}

float WaterGrid::flowZ(std::size_t cell) const {
    return 0.5f * (m_flowZ[cell] + m_flowZ[cell + static_cast<std::size_t>(m_x)]);
}

float WaterGrid::sampleFlowX(float x, float z) const {
    const Between i = between(x, m_x + 1);
    const Between k = between(z - 0.5f, m_z);
    return mix(mix(m_flowX[faceX(i.a, k.a)], m_flowX[faceX(i.b, k.a)], i.t),
               mix(m_flowX[faceX(i.a, k.b)], m_flowX[faceX(i.b, k.b)], i.t), k.t);
}

float WaterGrid::sampleFlowZ(float x, float z) const {
    const Between i = between(x - 0.5f, m_x);
    const Between k = between(z, m_z + 1);
    return mix(mix(m_flowZ[index(i.a, k.a)], m_flowZ[index(i.b, k.a)], i.t),
               mix(m_flowZ[index(i.a, k.b)], m_flowZ[index(i.b, k.b)], i.t), k.t);
}

WaterGrid::Sample WaterGrid::sample(float x, float z) const {
    Sample out;
    x /= m_cellSize;
    z /= m_cellSize;
    if (m_depth.empty() || x < 0.0f || z < 0.0f || x > static_cast<float>(m_x) ||
        z > static_cast<float>(m_z)) {
        return out;
    }
    const std::size_t here =
        index(std::min(static_cast<int>(x), m_x - 1), std::min(static_cast<int>(z), m_z - 1));
    out.surface = surface(here);
    if (!wet(here)) {
        return out;
    }
    const Between i = between(x - 0.5f, m_x);
    const Between k = between(z - 0.5f, m_z);
    // Dry columns around it say nothing about the surface.
    const auto height = [&](int cx, int cz) {
        const std::size_t c = index(cx, cz);
        return wet(c) ? surface(c) : surface(here);
    };
    const float aa = height(i.a, k.a);
    const float ba = height(i.b, k.a);
    const float ab = height(i.a, k.b);
    const float bb = height(i.b, k.b);
    out.wet = true;
    out.surface = mix(mix(aa, ba, i.t), mix(ab, bb, i.t), k.t);
    out.depth = std::max(out.surface - m_ground[here], 0.0f);
    out.slopeX = mix(ba - aa, bb - ab, k.t) / m_cellSize;
    out.slopeZ = mix(ab - aa, bb - ba, i.t) / m_cellSize;
    out.flowX = sampleFlowX(x, z);
    out.flowZ = sampleFlowZ(x, z);
    return out;
}

double WaterGrid::volume() const {
    const double area = static_cast<double>(m_cellSize) * (m_z > 1 ? m_cellSize : 1.0f);
    return std::accumulate(m_depth.begin(), m_depth.end(), 0.0) * area;
}

float WaterGrid::addVolume(float x, float z, float radius, float volume) {
    if (m_depth.empty() || volume == 0.0f) {
        return 0.0f;
    }
    const float r = std::max(radius / m_cellSize, 0.5f);
    x /= m_cellSize;
    z = m_z > 1 ? z / m_cellSize : 0.5f;
    std::vector<std::pair<std::size_t, float>> cells;
    float total = 0.0f;
    for (int cz = std::max(static_cast<int>(z - r), 0);
         cz <= std::min(static_cast<int>(z + r), m_z - 1); ++cz) {
        for (int cx = std::max(static_cast<int>(x - r), 0);
             cx <= std::min(static_cast<int>(x + r), m_x - 1); ++cx) {
            const float dx = static_cast<float>(cx) + 0.5f - x;
            const float dz = static_cast<float>(cz) + 0.5f - z;
            const float share = 1.0f - (dx * dx + dz * dz) / ((r + 0.5f) * (r + 0.5f));
            if (share > 0.0f) {
                cells.emplace_back(index(cx, cz), share);
                total += share;
            }
        }
    }
    if (total <= 0.0f) {
        return 0.0f;
    }
    const float area = m_cellSize * (m_z > 1 ? m_cellSize : 1.0f);
    float moved = 0.0f;
    for (const auto& [cell, share] : cells) {
        const float change = std::max(volume * share / (total * area), -m_depth[cell]);
        m_depth[cell] += change;
        moved += change * area;
    }
    if (moved != 0.0f) {
        wake();
        ++m_revision;
    }
    return moved;
}

void WaterGrid::push(float x, float z, float radius, float flowX, float flowZ) {
    if (m_depth.empty()) {
        return;
    }
    const float r = std::max(radius / m_cellSize, 1.0f);
    x /= m_cellSize;
    z = m_z > 1 ? z / m_cellSize : 0.5f;
    const auto shareAt = [&](float fx, float fz) {
        const float dx = fx - x;
        const float dz = fz - z;
        return std::max(1.0f - (dx * dx + dz * dz) / (r * r), 0.0f);
    };
    const int x0 = std::max(static_cast<int>(x - r), 0);
    const int x1 = std::min(static_cast<int>(x + r) + 1, m_x);
    const int z0 = std::max(static_cast<int>(z - r), 0);
    const int z1 = std::min(static_cast<int>(z + r) + 1, m_z);
    for (int cz = z0; cz <= z1; ++cz) {
        for (int cx = x0; cx <= x1; ++cx) {
            const auto fx = static_cast<float>(cx);
            const auto fz = static_cast<float>(cz);
            if (cz < m_z && cx > 0 && cx < m_x) {
                m_flowX[faceX(cx, cz)] += flowX * shareAt(fx, fz + 0.5f);
            }
            if (cx < m_x && cz > 0 && cz < m_z) {
                m_flowZ[index(cx, cz)] += flowZ * shareAt(fx + 0.5f, fz);
            }
        }
    }
    wake();
}

void WaterGrid::clearDisplaced() {
    std::ranges::fill(m_displaceTo, 0.0f);
}

bool WaterGrid::restore(std::span<const float> depths, std::span<const float> flowsX,
                        std::span<const float> flowsZ) {
    if (depths.size() != m_depth.size() || flowsX.size() != m_flowX.size() ||
        flowsZ.size() != m_flowZ.size()) {
        return false;
    }
    std::ranges::copy(depths, m_depth.begin());
    std::ranges::copy(flowsX, m_flowX.begin());
    std::ranges::copy(flowsZ, m_flowZ.begin());
    std::ranges::fill(m_displaced, 0.0f);
    wake();
    ++m_revision;
    return true;
}

// --- Stepping ----------------------------------------------------------------------------

void WaterGrid::step(float dt, float gravity) {
    if (m_depth.empty() || dt <= 0.0f) {
        return;
    }
    float moved = 0.0f;
    for (std::size_t c = 0; c < m_displaced.size(); ++c) {
        // Not all at once: something falling in pushes water aside, not away.
        const float change = (m_displaceTo[c] - m_displaced[c]) * std::min(15.0f * dt, 1.0f);
        moved = std::max(moved, std::abs(change));
        m_displaced[c] += change;
    }
    if (moved > 2e-3f * m_cellSize) {
        wake();
    }
    if (calm()) {
        return;
    }
    gravity = std::max(gravity, 0.0f);
    float deepest = 0.0f;
    for (std::size_t c = 0; c < m_depth.size(); ++c) {
        deepest = std::max(deepest, m_depth[c] + m_displaced[c]);
    }
    float fastest = 0.0f;
    for (const float flow : m_flowX) {
        fastest = std::max(fastest, std::abs(flow));
    }
    for (const float flow : m_flowZ) {
        fastest = std::max(fastest, std::abs(flow));
    }
    const float wanted =
        dt * (std::sqrt(gravity * deepest) + 0.5f * fastest) / (kReach * m_cellSize);
    const int substeps = std::clamp(static_cast<int>(std::ceil(wanted)), 1, kMaxSubsteps);
    const float h = dt / static_cast<float>(substeps);
    // Waves in water deeper than this would outrun the grid.
    const float speed = kReach * m_cellSize / h;
    deepest = gravity > 0.0f ? speed * speed / gravity : deepest;

    m_depthBefore = m_depth;
    for (int i = 0; i < substeps; ++i) {
        substep(h, gravity, deepest);
    }

    float change = 0.0f;
    for (std::size_t c = 0; c < m_depth.size(); ++c) {
        change = std::max(change, std::abs(m_depth[c] - m_depthBefore[c]));
    }
    m_quietSteps = change > 2e-4f * m_cellSize ? 0 : m_quietSteps + 1;
    if (calm()) {
        std::ranges::fill(m_flowX, 0.0f);
        std::ranges::fill(m_flowZ, 0.0f);
    }
    ++m_revision;
}

void WaterGrid::substep(float dt, float gravity, float deepest) {
    advect(dt);
    accelerate(dt, gravity);
    treatEdges(dt, gravity);
    moveWater(dt, deepest);
}

/// Currents carry themselves along.
void WaterGrid::advect(float dt) {
    const float scale = dt / m_cellSize;
    parallelFor(static_cast<std::size_t>(m_z), kRows, [&](std::size_t begin, std::size_t end) {
        for (auto z = static_cast<int>(begin); z < static_cast<int>(end); ++z) {
            const float fz = static_cast<float>(z) + 0.5f;
            for (int x = 1; x < m_x; ++x) {
                const float u = m_flowX[faceX(x, z)];
                const auto fx = static_cast<float>(x);
                const float w = m_z > 1 ? sampleFlowZ(fx, fz) : 0.0f;
                m_nextX[faceX(x, z)] = sampleFlowX(fx - u * scale, fz - w * scale);
            }
            if (z == 0) {
                continue;
            }
            for (int x = 0; x < m_x; ++x) {
                const float w = m_flowZ[index(x, z)];
                const float fx = static_cast<float>(x) + 0.5f;
                const auto line = static_cast<float>(z);
                const float u = sampleFlowX(fx, line);
                m_nextZ[index(x, z)] = sampleFlowZ(fx - u * scale, line - w * scale);
            }
        }
    });
    m_flowX.swap(m_nextX);
    m_flowZ.swap(m_nextZ);
}

/// Water flows toward where its surface is lower.
void WaterGrid::accelerate(float dt, float gravity) {
    const float pull = gravity * dt / m_cellSize;
    const float keep = std::exp(-damping * dt);
    const float fastest = m_cellSize / dt;
    const float dry = dryDepth();
    const auto flow = [&](float before, std::size_t a, std::size_t b) {
        const float da = m_depth[a];
        const float db = m_depth[b];
        const float sa = surface(a);
        const float sb = surface(b);
        // Nothing flows out of a dry column, or up onto higher ground.
        if ((da <= dry && db <= dry) || (da <= dry && sb <= m_ground[a]) ||
            (db <= dry && sa <= m_ground[b])) {
            return 0.0f;
        }
        float v = before * keep + (sa - sb) * pull;
        // The ground slows thin water down the most.
        v /= 1.0f + 0.01f * std::abs(v) * dt / std::max(std::max(da, db), dry);
        // So does the underside of what floats. Without this, things bobbing in a
        // small pool and the waves they make would drive each other.
        const float hull = m_displaced[a] + m_displaced[b];
        if (hull > 0.0f) {
            v /= 1.0f + 15.0f * dt * std::min(2.0f * hull / std::max(da + db + hull, dry), 1.0f);
        }
        return std::clamp(v, -fastest, fastest);
    };
    parallelFor(static_cast<std::size_t>(m_z), kRows, [&](std::size_t begin, std::size_t end) {
        for (auto z = static_cast<int>(begin); z < static_cast<int>(end); ++z) {
            for (int x = 1; x < m_x; ++x) {
                float& v = m_flowX[faceX(x, z)];
                v = flow(v, index(x - 1, z), index(x, z));
            }
            for (int x = 0; z > 0 && x < m_x; ++x) {
                float& v = m_flowZ[index(x, z)];
                v = flow(v, index(x, z - 1), index(x, z));
            }
        }
    });
}

void WaterGrid::treatEdges(float dt, float gravity) {
    const float fastest = 0.5f * m_cellSize / dt;
    // Speed out through a side of the grid, from the column next to it.
    const auto out = [&](std::size_t cell, float before) {
        const float depth = m_depth[cell];
        switch (edges) {
        case WaterEdges::Walls:
            return 0.0f;
        case WaterEdges::Open:
            // As fast as water falls over an edge.
            return std::min(std::sqrt(gravity * depth), fastest);
        case WaterEdges::Level:
            if (m_ground[cell] >= level && depth <= dryDepth()) {
                return 0.0f;
            }
            // Moves so that waves pass through instead of bouncing back.
            return std::clamp(mix(before,
                                  (surface(cell) - level) *
                                      std::sqrt(gravity / std::max(depth, 0.1f * m_cellSize)),
                                  0.5f),
                              -fastest, fastest);
        }
        return 0.0f;
    };
    for (int z = 0; z < m_z; ++z) {
        float& left = m_flowX[faceX(0, z)];
        left = -out(index(0, z), -left);
        float& right = m_flowX[faceX(m_x, z)];
        right = out(index(m_x - 1, z), right);
    }
    for (int x = 0; m_z > 1 && x < m_x; ++x) {
        float& near = m_flowZ[index(x, 0)];
        near = -out(index(x, 0), -near);
        float& far = m_flowZ[index(x, m_z)];
        far = out(index(x, m_z - 1), far);
    }
}

/// Moves water between columns. What leaves one arrives in the next, and no
/// column gives more than it has.
void WaterGrid::moveWater(float dt, float deepest) {
    const float scale = dt / m_cellSize;
    // Depth of the water that crosses a face: that of the side it comes from,
    // above the higher ground of the two.
    const auto crossing = [&](float v, std::size_t a, std::size_t b) {
        const std::size_t from = v > 0.0f ? a : b;
        const std::size_t to = v > 0.0f ? b : a;
        const float step = std::max(m_ground[to] - m_ground[from], 0.0f);
        return v * scale *
               std::clamp(m_depth[from] + m_displaced[from] - step, 0.0f,
                          std::min(deepest, m_depth[from]));
    };
    const auto beyond = [&](float outward, std::size_t cell) {
        // Water that comes in from outside is as deep as it is here.
        const float depth =
            outward > 0.0f ? m_depth[cell] : std::max(level - m_ground[cell], m_depth[cell]);
        return outward * scale * std::min(depth, deepest);
    };
    parallelFor(static_cast<std::size_t>(m_z), kRows, [&](std::size_t begin, std::size_t end) {
        for (auto z = static_cast<int>(begin); z < static_cast<int>(end); ++z) {
            for (int x = 0; x <= m_x; ++x) {
                const std::size_t f = faceX(x, z);
                const float v = m_flowX[f];
                m_nextX[f] = x == 0     ? -beyond(-v, index(0, z))
                             : x == m_x ? beyond(v, index(m_x - 1, z))
                                        : crossing(v, index(x - 1, z), index(x, z));
            }
            for (int x = 0; x < m_x; ++x) {
                const std::size_t c = index(x, z);
                m_nextZ[c] =
                    z == 0 ? -beyond(-m_flowZ[c], c) : crossing(m_flowZ[c], index(x, z - 1), c);
            }
        }
    });
    for (int x = 0; x < m_x; ++x) {
        const std::size_t f = index(x, m_z);
        m_nextZ[f] = beyond(m_flowZ[f], index(x, m_z - 1));
    }
    const auto row = static_cast<std::size_t>(m_x);
    parallelFor(static_cast<std::size_t>(m_z), kRows, [&](std::size_t begin, std::size_t end) {
        for (auto z = static_cast<int>(begin); z < static_cast<int>(end); ++z) {
            for (int x = 0; x < m_x; ++x) {
                const std::size_t c = index(x, z);
                const float leaving = std::max(-m_nextX[faceX(x, z)], 0.0f) +
                                      std::max(m_nextX[faceX(x + 1, z)], 0.0f) +
                                      std::max(-m_nextZ[c], 0.0f) +
                                      std::max(m_nextZ[c + row], 0.0f);
                m_share[c] = leaving > m_depth[c] ? m_depth[c] / leaving : 1.0f;
            }
        }
    });
    parallelFor(static_cast<std::size_t>(m_z), kRows, [&](std::size_t begin, std::size_t end) {
        // What crosses a face, cut to what the column it leaves can afford.
        const auto limited = [&](float amount, std::size_t a, bool hasA, std::size_t b, bool hasB) {
            return amount > 0.0f ? (hasA ? amount * m_share[a] : amount)
                                 : (hasB ? amount * m_share[b] : amount);
        };
        for (auto z = static_cast<int>(begin); z < static_cast<int>(end); ++z) {
            for (int x = 0; x < m_x; ++x) {
                const std::size_t c = index(x, z);
                const float left = limited(m_nextX[faceX(x, z)], c - 1, x > 0, c, true);
                const float right = limited(m_nextX[faceX(x + 1, z)], c, true, c + 1, x + 1 < m_x);
                const float near = limited(m_nextZ[c], c - row, z > 0, c, true);
                const float far = limited(m_nextZ[c + row], c, true, c + row, z + 1 < m_z);
                m_depth[c] = std::max(m_depth[c] + left - right + near - far, 0.0f);
            }
        }
    });
}

} // namespace splitter
