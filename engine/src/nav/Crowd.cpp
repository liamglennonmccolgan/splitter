// An altered version of DetourCrowd.cpp from Recast & Detour 1.6.0:
//
// Copyright (c) 2009-2010 Mikko Mononen memon@inside.org
//
// This software is provided 'as-is', without any express or implied warranty. In no event
// will the authors be held liable for any damages arising from the use of this software.
// Permission is granted to anyone to use this software for any purpose, including
// commercial applications, and to alter it and redistribute it freely, subject to the
// following restrictions:
// 1. The origin of this software must not be misrepresented; you must not claim that you
//    wrote the original software. If you use this software in a product, an acknowledgment
//    in the product documentation would be appreciated but is not required.
// 2. Altered source versions must be plainly marked as such, and must not be
//    misrepresented as being the original software.
// 3. This notice may not be removed or altered from any source distribution.
#include "nav/Crowd.hpp"

#include "nav/NavMesh.hpp"
#include "splitter/core/Parallel.hpp"

#include <DetourCommon.h>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace splitter::nav {

namespace {

constexpr int kQueryNodes = 4096;
/// Agents per piece of a parallel loop.
constexpr std::size_t kGrain = 32;
/// Each agent looks this far for others and for walls, in radii.
constexpr float kLookAround = 12.0f;
/// How far ahead to look for a shorter way, in radii.
constexpr float kLookAhead = 30.0f;
/// Seconds between searches for a shorter way around a corner.
constexpr float kShortcutInterval = 1.0f;
/// Polygons ahead that have to be there still.
constexpr int kCheckAhead = 10;
/// Shortest time before an agent whose path was cut off looks for the rest, in seconds.
constexpr float kExtendInterval = 1.0f;
constexpr float kSeparation = 2.0f;
/// Share of an overlap to undo each time.
constexpr float kPart = 0.7f;
/// Slower than this is standing, in meters per second.
constexpr float kStill = 1e-3f;
/// A walking agent slower than this share of its speed is held up.
constexpr float kHeldUpSpeed = 0.25f;
/// Seconds of being held up before an agent stops going around those who stand still, and
/// pushes between them instead. Otherwise the last of a group to arrive can wait behind the
/// first forever.
constexpr float kPatience = 1.0f;
constexpr float kMostHeldUp = 2.0f;

struct Point {
    explicit Point(Vec3 p) : v{p.x, p.y, p.z} {}
    operator const float*() const { return v; }
    float v[3];
};

Vec3 flat(Vec3 v) {
    return {v.x, 0.0f, v.z};
}

Vec3 direction(Vec3 v) {
    const float far = length(v);
    return far > 1e-6f ? v / far : Vec3{};
}

std::size_t hashCell(int x, int z, std::size_t mask) {
    const std::uint32_t h =
        static_cast<std::uint32_t>(x) * 0x8DA6B343u ^ static_cast<std::uint32_t>(z) * 0xD8163841u;
    return static_cast<std::size_t>(h ^ (h >> 15)) & mask;
}

} // namespace

Crowd::Crowd(const dtNavMesh* mesh, const dtQueryFilter& filter, float reach)
    : m_mesh(mesh), m_filter(filter), m_placing{2.0f * reach, 1.5f * reach, 2.0f * reach} {}

// --- Threads -----------------------------------------------------------------------------

std::unique_ptr<Crowd::Tools> Crowd::takeTools() {
    {
        const std::scoped_lock lock(m_toolsLock);
        if (!m_tools.empty()) {
            auto tools = std::move(m_tools.back());
            m_tools.pop_back();
            return tools;
        }
    }
    auto tools = std::make_unique<Tools>();
    tools->query.init(m_mesh, kQueryNodes);
    tools->avoidance.init(static_cast<int>(kNeighbors), 8);
    tools->path.resize(kMaxPath);
    return tools;
}

void Crowd::returnTools(std::unique_ptr<Tools> tools) {
    const std::scoped_lock lock(m_toolsLock);
    m_tools.push_back(std::move(tools));
}

template <typename Body> void Crowd::each(std::size_t count, std::size_t grain, const Body& body) {
    parallelFor(count, grain, [&](std::size_t begin, std::size_t end) {
        auto tools = takeTools();
        for (std::size_t i = begin; i < end; ++i) {
            body(*tools, i);
        }
        returnTools(std::move(tools));
    });
}

// --- Agents and their paths --------------------------------------------------------------

dtPolyRef Crowd::snap(const dtNavMeshQuery& query, Vec3 point, Vec3 reach, Vec3& snapped) const {
    dtPolyRef poly = 0;
    float nearest[3];
    if (dtStatusFailed(
            query.findNearestPoly(Point(point), Point(reach), &m_filter, &poly, nearest)) ||
        poly == 0) {
        return 0;
    }
    snapped = toVec3(nearest);
    return poly;
}

int Crowd::add(Vec3 position, const Params& params) {
    int number = 0;
    if (m_free.empty()) {
        number = static_cast<int>(m_agents.size());
        m_agents.push_back(std::make_unique<Agent>());
        m_agents.back()->corridor.init(kMaxPath);
    } else {
        number = m_free.back();
        m_free.pop_back();
    }
    Agent& a = at(number);
    auto tools = takeTools();
    const dtPolyRef poly = snap(tools->query, position, m_placing, position);
    returnTools(std::move(tools));
    a.active = true;
    a.placed = poly != 0;
    a.walking = a.lost = a.replan = false;
    a.params = params;
    a.position = position;
    a.velocity = a.wanted = a.planned = {};
    a.wantedSpeed = 0.0f;
    a.corridor.reset(poly, Point(position));
    a.walls.reset();
    // Not everyone at once.
    a.sinceShortcut = kShortcutInterval * static_cast<float>(number % 64) / 64.0f;
    a.neighborCount = 0;
    a.cornerCount = 0;
    return number;
}

void Crowd::remove(int agent) {
    at(agent).active = false;
    m_free.push_back(agent);
}

void Crowd::move(int agent, Vec3 position) {
    Agent& a = at(agent);
    auto tools = takeTools();
    a.corridor.movePosition(Point(position), &tools->query, &m_filter);
    returnTools(std::move(tools));
    a.position = toVec3(a.corridor.getPos());
}

void Crowd::stop(int agent) {
    Agent& a = at(agent);
    a.walking = a.lost = a.replan = false;
    a.wanted = {};
}

void Crowd::plan(std::span<Order> orders) {
    each(orders.size(), 4, [&](Tools& tools, std::size_t i) { planOne(tools, orders[i]); });
}

void Crowd::planOne(Tools& tools, Order& order) {
    Agent& a = at(order.agent);
    const dtNavMeshQuery& query = tools.query;
    order.result = Plan::Unreachable;
    const Vec3 around{kSnapSideways, std::max(kSnapSideways, kSnapVertical), kSnapSideways};
    dtPolyRef goal = snap(query, order.destination, around, order.target);
    // The agent's polygon may be gone if its tile was just rebuilt; find it again.
    dtPolyRef start = a.corridor.getFirstPoly();
    Vec3 from = a.position;
    if (!query.isValidPolyRef(start, &m_filter)) {
        start = snap(query, a.position, around, from);
    }
    if (!a.placed || goal == 0 || start == 0) {
        return;
    }
    int count = 0;
    query.findPath(start, goal, Point(from), Point(order.target), &m_filter, tools.path.data(),
                   &count, kMaxPath);
    if (count == 0) {
        return;
    }
    const dtPolyRef last = tools.path[static_cast<std::size_t>(count - 1)];
    order.result = last == goal ? Plan::Reached : Plan::Partial;
    if (last != goal) {
        // Aim at the closest point that can be reached, so that the agent walks there.
        float closest[3];
        query.closestPointOnPoly(last, Point(order.target), closest, nullptr);
        order.target = toVec3(closest);
        goal = last;
    }
    a.corridor.reset(start, Point(from));
    a.corridor.setCorridor(Point(order.target), tools.path.data(), count);
    a.position = from;
    a.targetPoly = goal;
    a.target = order.target;
    a.walking = true;
    a.lost = a.replan = false;
    a.sincePlan = 0.0f;
}

/// Finds the way again where the navmesh changed.
void Crowd::checkPath(Tools& tools, Agent& a, float dt) {
    a.sincePlan += dt;
    dtNavMeshQuery& query = tools.query;
    bool replan = false;
    if (!query.isValidPolyRef(a.corridor.getFirstPoly(), &m_filter)) {
        Vec3 position = a.position;
        const dtPolyRef poly = snap(query, a.position, m_placing, position);
        a.walls.reset();
        if (poly == 0) {
            a.corridor.reset(0, Point(position));
            a.placed = false;
            a.lost = a.walking;
            a.walking = false;
            return;
        }
        // Keep the rest of the path: it may still be good.
        a.corridor.fixPathStart(poly, Point(position));
        a.position = position;
        replan = true;
    }
    if (!a.walking) {
        return;
    }
    if (!query.isValidPolyRef(a.targetPoly, &m_filter)) {
        a.targetPoly = snap(query, a.target, m_placing, a.target);
        replan = true;
    }
    replan = replan || !a.corridor.isValid(kCheckAhead, &query, &m_filter) ||
             (a.sincePlan > kExtendInterval && a.corridor.getPathCount() < kCheckAhead &&
              a.corridor.getLastPoly() != a.targetPoly);
    if (!replan) {
        return;
    }
    int count = 0;
    if (a.targetPoly != 0) {
        query.findPath(a.corridor.getFirstPoly(), a.targetPoly, Point(a.position), Point(a.target),
                       &m_filter, tools.path.data(), &count, kMaxPath);
    }
    if (count == 0) {
        a.corridor.reset(a.corridor.getFirstPoly(), Point(a.position));
        a.walking = false;
        a.lost = true;
        return;
    }
    Vec3 end = a.target;
    const dtPolyRef last = tools.path[static_cast<std::size_t>(count - 1)];
    if (last != a.targetPoly) {
        float closest[3];
        query.closestPointOnPoly(last, Point(a.target), closest, nullptr);
        end = toVec3(closest);
    }
    a.corridor.setCorridor(Point(end), tools.path.data(), count);
    a.sincePlan = 0.0f;
}

// --- Steering ----------------------------------------------------------------------------

/// Puts agents on the same square of ground next to each other, and fills the table that
/// finds those on a square.
void Crowd::sortIntoCells() {
    const std::size_t count = m_active.size();
    float range = 0.0f;
    for (const int i : m_active) {
        range += at(i).params.radius * kLookAround;
    }
    m_cellSize = std::max(0.5f * range / static_cast<float>(count), 0.01f);
    std::size_t buckets = 64;
    while (buckets < count * 2) {
        buckets *= 2;
    }
    m_cellStart.assign(buckets + 1, 0);
    const auto standing = [&](int i) {
        const Agent& a = at(i);
        return Standing{a.position, a.params.height,
                        static_cast<int>(std::floor(a.position.x / m_cellSize)),
                        static_cast<int>(std::floor(a.position.z / m_cellSize)), i};
    };
    for (const int i : m_active) {
        const Standing s = standing(i);
        ++m_cellStart[hashCell(s.cellX, s.cellZ, buckets - 1) + 1];
    }
    std::partial_sum(m_cellStart.begin(), m_cellStart.end(), m_cellStart.begin());
    m_standing.resize(count);
    std::vector<std::uint32_t> next(m_cellStart.begin(), m_cellStart.end() - 1);
    for (const int i : m_active) {
        const Standing s = standing(i);
        m_standing[next[hashCell(s.cellX, s.cellZ, buckets - 1)]++] = s;
    }
}

void Crowd::findNeighbors(Agent& a, int self) {
    const float range = a.params.radius * kLookAround;
    const std::size_t mask = m_cellStart.size() - 2;
    const auto cellOf = [&](float v) { return static_cast<int>(std::floor(v / m_cellSize)); };
    std::array<float, kNeighbors> distances{};
    std::size_t found = 0;
    float farthest = range * range;
    const int x1 = cellOf(a.position.x + range);
    const int z1 = cellOf(a.position.z + range);
    for (int z = cellOf(a.position.z - range); z <= z1; ++z) {
        for (int x = cellOf(a.position.x - range); x <= x1; ++x) {
            const std::size_t bucket = hashCell(x, z, mask);
            for (std::uint32_t s = m_cellStart[bucket]; s < m_cellStart[bucket + 1]; ++s) {
                const Standing& other = m_standing[s];
                const float dx = other.position.x - a.position.x;
                const float dz = other.position.z - a.position.z;
                const float far = dx * dx + dz * dz;
                // Other squares can share the bucket. On other floors, others are no matter.
                if (far >= farthest || other.cellX != x || other.cellZ != z ||
                    other.agent == self ||
                    std::abs(other.position.y - a.position.y) >=
                        0.5f * (a.params.height + other.height)) {
                    continue;
                }
                std::size_t place = found < kNeighbors ? found++ : kNeighbors - 1;
                for (; place > 0 && distances[place - 1] > far; --place) {
                    distances[place] = distances[place - 1];
                    a.neighbors[place] = a.neighbors[place - 1];
                }
                distances[place] = far;
                a.neighbors[place] = other.agent;
                if (found == kNeighbors) {
                    farthest = distances[kNeighbors - 1];
                }
            }
        }
    }
    a.neighborCount = found;
}

bool Crowd::squeezesPast(const Agent& agent, const Agent& other) {
    return agent.heldUp > kPatience && !other.walking;
}

/// The velocity that takes an agent along its path, and a little away from others.
void Crowd::steer(Tools& tools, Agent& a, float dt) {
    a.wanted = {};
    a.cornerCount = 0;
    if (!a.walking) {
        return;
    }
    dtNavMeshQuery& query = tools.query;
    a.sinceShortcut += dt;
    if (a.sinceShortcut >= kShortcutInterval) {
        a.sinceShortcut = 0.0f;
        a.corridor.optimizePathTopology(&query, &m_filter);
    }
    a.cornerCount = a.corridor.findCorners(a.corners.data(), a.cornerFlags.data(),
                                           a.cornerPolys.data(), kCorners, &query, &m_filter);
    if (a.cornerCount == 0) {
        return;
    }
    // Take a short cut if the corner after the next one is in sight.
    const float* ahead = &a.corners[static_cast<std::size_t>(3 * std::min(1, a.cornerCount - 1))];
    a.corridor.optimizePathVisibility(ahead, a.params.radius * kLookAhead, &query, &m_filter);

    // Head for the next corner, already leaning toward the one after it.
    const Vec3 first = flat(toVec3(a.corners.data()) - a.position);
    const Vec3 second = direction(flat(toVec3(ahead) - a.position));
    const Vec3 way = direction(first - second * (length(first) * 0.5f));
    // Slow down for the end of the path.
    const float slowing = 2.0f * a.params.radius;
    float share = 1.0f;
    const auto end = static_cast<std::size_t>(a.cornerCount - 1);
    if ((a.cornerFlags[end] & DT_STRAIGHTPATH_END) != 0) {
        share = std::min(length(flat(toVec3(&a.corners[3 * end]) - a.position)) / slowing, 1.0f);
    }
    a.wantedSpeed = a.params.speed;
    a.wanted = way * (a.wantedSpeed * share);

    if (!a.params.avoidOthers) {
        return;
    }
    const float range = a.params.radius * kLookAround;
    Vec3 apart;
    int count = 0;
    for (std::size_t n = 0; n < a.neighborCount; ++n) {
        const Agent& other = at(a.neighbors[n]);
        const Vec3 away = flat(a.position - other.position);
        const float far = length(away);
        if (far * far < 1e-5f || far > range || squeezesPast(a, other)) {
            continue;
        }
        apart += away * (kSeparation * (1.0f - far * far / (range * range)) / far);
        ++count;
    }
    if (count > 0) {
        a.wanted += apart / static_cast<float>(count);
        const float speed = lengthSquared(a.wanted);
        const float most = a.wantedSpeed * a.wantedSpeed;
        if (speed > most) {
            a.wanted = a.wanted * (most / speed);
        }
    }
}

/// Picks the velocity closest to the wanted one that does not run into anyone soon.
void Crowd::avoid(Tools& tools, Agent& a) const {
    a.planned = a.wanted;
    if (!a.params.avoidOthers) {
        return;
    }
    const auto still = [](const Agent& agent) {
        return lengthSquared(agent.velocity) < kStill * kStill &&
               lengthSquared(agent.wanted) < kStill * kStill;
    };
    const auto neighbors = std::span(a.neighbors).first(a.neighborCount);
    if (still(a) && std::ranges::all_of(neighbors, [&](int n) { return still(at(n)); })) {
        a.planned = {};
        return;
    }
    static const dtObstacleAvoidanceParams kParams = [] {
        dtObstacleAvoidanceParams p{};
        p.velBias = 0.4f;
        p.weightDesVel = 2.0f;
        p.weightCurVel = 0.75f;
        p.weightSide = 0.75f;
        p.weightToi = 2.5f;
        // Detour's own 2.5 s ahead makes agents crawl toward a destination next to a
        // wall; 1 s still steers smoothly around others.
        p.horizTime = 1.0f;
        p.gridSize = 33;
        p.adaptiveDivs = 7;
        p.adaptiveRings = 2;
        p.adaptiveDepth = 5;
        return p;
    }();
    tools.avoidance.reset();
    for (const int n : neighbors) {
        const Agent& other = at(n);
        if (squeezesPast(a, other)) {
            continue;
        }
        tools.avoidance.addCircle(Point(other.position), other.params.radius, Point(other.velocity),
                                  Point(other.wanted));
    }
    const Point position(a.position);
    for (int i = 0; i < a.walls.getSegmentCount(); ++i) {
        const float* wall = a.walls.getSegment(i);
        if (dtTriArea2D(position, wall, wall + 3) >= 0.0f) {
            tools.avoidance.addSegment(wall, wall + 3);
        }
    }
    float planned[3];
    tools.avoidance.sampleVelocityAdaptive(position, a.params.radius, a.wantedSpeed,
                                           Point(a.velocity), Point(a.wanted), planned, &kParams);
    a.planned = toVec3(planned);
}

/// How far to step aside for those an agent overlaps.
void Crowd::keepApart(Agent& a, int self) const {
    a.shift = {};
    int count = 0;
    for (std::size_t n = 0; n < a.neighborCount; ++n) {
        const Agent& other = at(a.neighbors[n]);
        Vec3 away = flat(a.position - other.position);
        const float touching = a.params.radius + other.params.radius;
        const float far = length(away);
        if (far > touching || squeezesPast(a, other)) {
            continue;
        }
        if (squeezesPast(other, a)) {
            // Step out of its way to the side, rather than being pushed along in front.
            const Vec3 way = direction(flat(other.wanted));
            const Vec3 aside{way.z, 0.0f, -way.x};
            const float off = dot(away, aside);
            a.shift += aside * ((off < 0.0f ? -1.0f : 1.0f) * (touching - far) * 0.5f * kPart);
            ++count;
            continue;
        }
        float share = 0.01f;
        if (far < 1e-4f) {
            // In the same place: part in opposite directions.
            const float side = self > a.neighbors[n] ? -1.0f : 1.0f;
            away = Vec3{a.wanted.z, 0.0f, -a.wanted.x} * side;
        } else {
            share = (touching - far) * 0.5f * kPart / far;
        }
        a.shift += away * share;
        ++count;
    }
    if (count > 0) {
        a.shift = a.shift / static_cast<float>(count);
    }
}

/// Each loop reads of other agents only what loops before it wrote, so the order in which
/// agents are worked on makes no difference.
void Crowd::step(float dt) {
    const auto collect = [&] {
        m_active.clear();
        for (std::size_t i = 0; i < m_agents.size(); ++i) {
            if (m_agents[i]->active && m_agents[i]->placed) {
                m_active.push_back(static_cast<int>(i));
            }
        }
    };
    collect();
    const auto forActive = [&](const auto& body) {
        each(m_active.size(), kGrain,
             [&](Tools& tools, std::size_t i) { body(tools, at(m_active[i]), m_active[i]); });
    };
    forActive([&](Tools& tools, Agent& a, int) { checkPath(tools, a, dt); });
    collect(); // some may have lost the ground under them
    if (m_active.empty()) {
        return;
    }
    sortIntoCells();
    forActive([&](Tools& tools, Agent& a, int self) {
        const float range = a.params.radius * kLookAround;
        const Vec3 center = toVec3(a.walls.getCenter());
        if (lengthSquared(flat(a.position - center)) > 0.0625f * range * range ||
            !a.walls.isValid(&tools.query, &m_filter)) {
            a.walls.update(a.corridor.getFirstPoly(), Point(a.position), range, &tools.query,
                           &m_filter);
        }
        findNeighbors(a, self);
        steer(tools, a, dt);
    });
    forActive([&](Tools& tools, Agent& a, int) { avoid(tools, a); });
    for (const int i : m_active) {
        Agent& a = at(i);
        const Vec3 change = a.planned - a.velocity;
        const float amount = length(change);
        const float most = a.params.acceleration * dt;
        a.velocity += amount > most ? change * (most / amount) : change;
        const float slow = kHeldUpSpeed * a.params.speed;
        const bool held = a.walking && lengthSquared(a.velocity) < slow * slow;
        a.heldUp = a.walking ? std::clamp(a.heldUp + (held ? dt : -dt), 0.0f, kMostHeldUp) : 0.0f;
        if (lengthSquared(a.velocity) > 1e-8f) {
            a.position += a.velocity * dt;
        } else {
            a.velocity = {};
        }
    }
    for (int round = 0; round < 4; ++round) {
        parallelFor(m_active.size(), 4 * kGrain, [&](std::size_t begin, std::size_t end) {
            for (std::size_t i = begin; i < end; ++i) {
                keepApart(at(m_active[i]), m_active[i]);
            }
        });
        for (const int i : m_active) {
            at(i).position += at(i).shift;
        }
    }
    forActive([&](Tools& tools, Agent& a, int) {
        const Vec3 on = toVec3(a.corridor.getPos());
        if (!(a.position == on)) {
            a.corridor.movePosition(Point(a.position), &tools.query, &m_filter);
            a.position = toVec3(a.corridor.getPos());
        }
        if (!a.walking) {
            a.corridor.reset(a.corridor.getFirstPoly(), Point(a.position));
        }
    });
}

} // namespace splitter::nav
