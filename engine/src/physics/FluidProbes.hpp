#pragma once
// Shared by the 2D and 3D answers to FluidSolids: finds the particles near a
// shape, and decides when liquid should wake a sleeping body.

#include "splitter/core/Math3D.hpp"
#include "splitter/fluid/FluidSolids.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

namespace splitter::detail {

/// Particles in groups that are close together, so that shapes far from a group
/// can skip all of it.
class ProbeGroups {
public:
    explicit ProbeGroups(const FluidProbe& probe) : m_probe(probe) {
        const float size = 8.0f * probe.reach;
        const auto cell = [&](float v) {
            return static_cast<std::uint64_t>(static_cast<std::int64_t>(std::floor(v / size))) &
                   0x1FFFFF;
        };
        std::vector<std::pair<std::uint64_t, std::uint32_t>> order(probe.to.size());
        for (std::uint32_t i = 0; i < order.size(); ++i) {
            const Vec3 p = probe.to[i];
            order[i] = {(cell(p.x) << 42) | (cell(p.y) << 21) | cell(p.z), i};
        }
        std::ranges::sort(order);
        m_particles.reserve(order.size());
        for (std::size_t i = 0; i < order.size(); ++i) {
            if (i == 0 || order[i].first != order[i - 1].first) {
                m_groups.push_back({pathOf(order[i].second), i, i});
            }
            Group& group = m_groups.back();
            const Aabb path = pathOf(order[i].second);
            group.bounds = join(group.bounds, path);
            group.last = i + 1;
            m_particles.push_back(order[i].second);
        }
        for (const Group& group : m_groups) {
            m_bounds = &group == &m_groups.front() ? group.bounds : join(m_bounds, group.bounds);
        }
    }

    /// Everywhere that solids could matter.
    [[nodiscard]] const Aabb& bounds() const { return m_bounds; }

    /// Finds the particles that could touch something inside `box`.
    void near(const Aabb& box, std::vector<std::uint32_t>& found) const {
        found.clear();
        for (const Group& group : m_groups) {
            if (!overlap(group.bounds, box)) {
                continue;
            }
            for (std::size_t i = group.first; i < group.last; ++i) {
                if (overlap(pathOf(m_particles[i]), box)) {
                    found.push_back(m_particles[i]);
                }
            }
        }
    }

    /// Whether a particle may have gone into or through something from another
    /// side than that of the surface now nearest to it (null if none is near).
    [[nodiscard]] bool suspicious(std::uint32_t particle, const Plane* nearest) const {
        if (nearest != nullptr) {
            return nearest->distanceTo(m_probe.from[particle]) < 0.0f;
        }
        const float far = 0.25f * m_probe.reach;
        return lengthSquared(m_probe.to[particle] - m_probe.from[particle]) > far * far;
    }

private:
    struct Group {
        Aabb bounds;
        std::size_t first;
        std::size_t last;
    };

    [[nodiscard]] Aabb pathOf(std::uint32_t i) const {
        const Vec3 a = m_probe.from[i];
        const Vec3 b = m_probe.to[i];
        const float r = m_probe.reach;
        return {{std::min(a.x, b.x) - r, std::min(a.y, b.y) - r, std::min(a.z, b.z) - r},
                {std::max(a.x, b.x) + r, std::max(a.y, b.y) + r, std::max(a.z, b.z) + r}};
    }
    static Aabb join(const Aabb& a, const Aabb& b) {
        return {
            {std::min(a.min.x, b.min.x), std::min(a.min.y, b.min.y), std::min(a.min.z, b.min.z)},
            {std::max(a.max.x, b.max.x), std::max(a.max.y, b.max.y), std::max(a.max.z, b.max.z)}};
    }
    static bool overlap(const Aabb& a, const Aabb& b) {
        return a.min.x <= b.max.x && b.min.x <= a.max.x && a.min.y <= b.max.y &&
               b.min.y <= a.max.y && a.min.z <= b.max.z && b.min.z <= a.max.z;
    }

    FluidProbe m_probe;
    std::vector<std::uint32_t> m_particles;
    std::vector<Group> m_groups;
    Aabb m_bounds;
};

/// Lets bodies that lie in calm liquid sleep. Physics engines wake a body that
/// is pushed, and liquid pushes all the time, so a sleeping body is only woken
/// once the liquid pushes it differently from when it fell asleep.
class SleepWatch {
public:
    /// Call at the start of each step.
    void begin() { ++m_step; }

    /// Whether to wake a body. `push` is the acceleration the liquid gives it.
    bool wakes(std::uint64_t id, bool sleeping, Vec3 push) {
        Entry& entry = m_entries[id];
        const bool fresh = entry.step + 1 < m_step;
        entry.step = m_step;
        // Particles push unevenly, so compare averages.
        entry.average = fresh ? push : entry.average + (push - entry.average) * 0.1f;
        if (!sleeping || fresh) {
            entry.asleep = entry.average;
            return !sleeping;
        }
        return length(entry.average - entry.asleep) > kChange;
    }

    /// Bodies the liquid held while they slept, and no longer touches.
    template <class Wake> void end(const Wake& wake) {
        for (auto it = m_entries.begin(); it != m_entries.end();) {
            if (it->second.step == m_step) {
                ++it;
                continue;
            }
            if (length(it->second.asleep) > kChange) {
                wake(it->first);
            }
            it = m_entries.erase(it);
        }
    }

private:
    /// In meters per second squared.
    static constexpr float kChange = 2.0f;

    struct Entry {
        Vec3 average;
        Vec3 asleep;
        std::uint64_t step = 0;
    };
    std::unordered_map<std::uint64_t, Entry> m_entries;
    std::uint64_t m_step = 1;
};

} // namespace splitter::detail
