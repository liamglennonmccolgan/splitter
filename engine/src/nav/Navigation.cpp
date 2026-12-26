#include "splitter/nav/Navigation.hpp"

#include "nav/Crowd.hpp"
#include "nav/NavMesh.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/physics/Physics.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <unordered_map>
#include <vector>

namespace splitter {

void registerNavComponents(ComponentRegistry& registry) {
    registry.add<NavMeshSettings>("NavMeshSettings")
        .field("agentRadius", &NavMeshSettings::agentRadius)
        .field("agentHeight", &NavMeshSettings::agentHeight)
        .field("maxClimb", &NavMeshSettings::maxClimb)
        .angle("maxSlope", &NavMeshSettings::maxSlope)
        .field("cellSize", &NavMeshSettings::cellSize)
        .field("cellHeight", &NavMeshSettings::cellHeight)
        .field("tileSize", &NavMeshSettings::tileSize);
    registry.add<NavArea>("NavArea")
        .field("size", &NavArea::size)
        .field("cost", &NavArea::cost)
        .field("blocked", &NavArea::blocked);
    registry.add<NavAgent>("NavAgent")
        .field("radius", &NavAgent::radius)
        .field("height", &NavAgent::height)
        .field("speed", &NavAgent::speed)
        .field("acceleration", &NavAgent::acceleration)
        .field("stoppingDistance", &NavAgent::stoppingDistance)
        .field("avoidOthers", &NavAgent::avoidOthers)
        .field("faceMovement", &NavAgent::faceMovement)
        .field("destination", &NavAgent::destination)
        .field("moving", &NavAgent::moving)
        .field("state", &NavAgent::state)
        .field("velocity", &NavAgent::velocity);
}

namespace {

using nav::Crowd;
using nav::flatDistance;

/// An agent moved by something else farther than this is placed again
/// instead of sliding its path along.
constexpr float kTeleportDistance = 1.5f;
/// Shortest time between re-plans after the navmesh changes, in seconds.
constexpr float kReplanInterval = 0.25f;
/// An agent near its destination that gets no closer than kProgress meters in
/// kStuckTime seconds is done: something (usually other agents) is in the way.
constexpr float kProgress = 0.05f;
constexpr float kStuckTime = 1.0f;

/// Orders planned in one step. An army sent off at once would otherwise hold up the game;
/// this way its last soldiers start a few steps after the first.
constexpr std::size_t kPlansPerStep = 128;

struct AgentRecord {
    int index = -1;
    std::uint64_t seen = 0; // the last step that found the agent in the world
    bool waiting = false;   // for its order to be planned
    Vec3 lastWritten;
    Vec3 lastDestination;
    bool lastMoving = false;
    bool requested = false;
    Vec3 target;          // the requested destination, snapped to the navmesh
    bool partial = false; // the destination cannot be reached; target is the closest point
    int version = 0;      // navmesh version the order was planned on
    float sincePlan = 0.0f;
    float bestDistance = 0.0f; // closest it has come to the target since `stuckTime` reset
    float stuckTime = 0.0f;
    float radius = 0.0f;
    float height = 0.0f;
    float speed = 0.0f;
    float acceleration = 0.0f;
    bool avoidOthers = true;
};

} // namespace

struct NavWorld::Impl {
    nav::NavMesh mesh;
    std::unique_ptr<Crowd> crowd;
    int crowdGeneration = -1;
    float crowdRadius = 0.0f;
    std::unordered_map<std::uint64_t, AgentRecord> agents;
    std::uint64_t steps = 0;
    /// Agents whose orders are still to be planned, the longest waiting first.
    std::vector<Entity> waiting;

    void clear() {
        crowd.reset();
        crowdRadius = 0.0f;
        agents.clear();
        waiting.clear();
        mesh.clear();
    }

    // --- Agents ---------------------------------------------------------------------------

    void ensureCrowd(float wantedRadius) {
        if (mesh.detour() == nullptr) {
            return;
        }
        if (!crowd || crowdGeneration != mesh.generation() || wantedRadius > crowdRadius) {
            crowdRadius = std::max(wantedRadius, crowdRadius);
            crowd = std::make_unique<Crowd>(mesh.detour(), mesh.filter(), crowdRadius);
            crowdGeneration = mesh.generation();
            for (auto& [id, agent] : agents) {
                agent.index = -1; // placed again in step()
            }
        }
        // NavArea costs may have changed.
        crowd->setFilter(mesh.filter());
    }

    static Crowd::Params paramsFor(const NavAgent& a) {
        return {a.radius, a.height, a.speed, a.acceleration, a.avoidOthers};
    }

    void planWaiting(World& world) {
        std::vector<Crowd::Order> orders;
        std::vector<Entity> ordered;
        std::size_t taken = 0;
        for (; taken < waiting.size() && orders.size() < kPlansPerStep; ++taken) {
            const Entity e = waiting[taken];
            const auto record = agents.find(e.toBits());
            if (record == agents.end() || !record->second.waiting) {
                continue; // gone, or told to stop
            }
            record->second.waiting = false;
            if (const auto* a = world.get<NavAgent>(e); a != nullptr && record->second.index >= 0) {
                Crowd::Order& order = orders.emplace_back();
                order.agent = record->second.index;
                order.destination = a->destination;
                ordered.push_back(e);
            }
        }
        waiting.erase(waiting.begin(), waiting.begin() + static_cast<std::ptrdiff_t>(taken));
        crowd->plan(orders);
        for (std::size_t i = 0; i < orders.size(); ++i) {
            AgentRecord& record = agents.at(ordered[i].toBits());
            NavAgent& a = *world.get<NavAgent>(ordered[i]);
            if (orders[i].result == Crowd::Plan::Unreachable) {
                crowd->stop(record.index);
                record.requested = false;
                a.moving = record.lastMoving = false;
                a.state = "unreachable";
                continue;
            }
            record.requested = true;
            record.partial = orders[i].result == Crowd::Plan::Partial;
            record.target = orders[i].target;
            record.version = mesh.version();
            record.sincePlan = 0.0f;
            record.bestDistance = 1e30f;
            record.stuckTime = 0.0f;
        }
    }

    void step(World& world, float dt) {
        ++steps;
        int count = 0;
        float maxRadius = 0.0f;
        world.each<NavAgent, Transform3D>([&](Entity, NavAgent& a, Transform3D&) {
            ++count;
            maxRadius = std::max(maxRadius, a.radius);
        });
        if (count == 0) {
            for (auto& [id, agent] : agents) {
                if (crowd && agent.index >= 0) {
                    crowd->remove(agent.index);
                }
            }
            agents.clear();
            waiting.clear();
            return;
        }
        mesh.update(world);
        ensureCrowd(maxRadius);
        if (!crowd) {
            return;
        }

        // Add, place, and command agents.
        world.each<NavAgent, Transform3D>([&](Entity e, NavAgent& a, Transform3D& t) {
            const std::uint64_t id = e.toBits();
            AgentRecord& record = agents[id];
            record.seen = steps;
            const bool paramsChanged =
                record.radius != a.radius || record.height != a.height || record.speed != a.speed ||
                record.acceleration != a.acceleration || record.avoidOthers != a.avoidOthers;
            const bool driven = world.has<CharacterController>(e);
            if (record.index >= 0) {
                if (paramsChanged) {
                    crowd->setParams(record.index, paramsFor(a));
                }
                // Follow moves made by physics (driven agents) or by game code (teleports).
                const Vec3 pos = t.position;
                if (driven || distance(pos, record.lastWritten) > 1e-4f) {
                    if (distance(pos, crowd->position(record.index)) > kTeleportDistance ||
                        !crowd->placed(record.index)) {
                        crowd->remove(record.index);
                        record.index = -1;
                    } else {
                        crowd->move(record.index, pos);
                    }
                }
            }
            if (record.index < 0) {
                record.index = crowd->add(t.position, paramsFor(a));
                record.lastWritten = t.position;
                // Re-issue the current order, if any, from the new place.
                record.lastMoving = false;
                record.requested = false;
            }
            record.radius = a.radius;
            record.height = a.height;
            record.speed = a.speed;
            record.acceleration = a.acceleration;
            record.avoidOthers = a.avoidOthers;

            record.sincePlan += dt;
            // The navmesh changed under a walking agent (a door opened, a bridge fell):
            // plan again, at most a few times a second.
            const bool replan = a.moving && record.requested && record.version != mesh.version() &&
                                record.sincePlan >= kReplanInterval;
            if (a.moving &&
                (replan || !record.lastMoving || !(a.destination == record.lastDestination))) {
                if (!record.waiting) {
                    record.waiting = true;
                    waiting.push_back(e);
                }
                a.state = "moving";
            } else if (!a.moving && record.lastMoving) {
                crowd->stop(record.index);
                record.requested = false;
                record.waiting = false;
                if (a.state == "moving") {
                    a.state = "idle";
                }
            }
            record.lastMoving = a.moving;
            record.lastDestination = a.destination;
        });
        for (auto it = agents.begin(); it != agents.end();) {
            if (it->second.seen == steps) {
                ++it;
            } else {
                if (it->second.index >= 0) {
                    crowd->remove(it->second.index);
                }
                it = agents.erase(it);
            }
        }

        planWaiting(world);
        crowd->step(dt);

        // Write results back.
        world.each<NavAgent, Transform3D>([&](Entity e, NavAgent& a, Transform3D& t) {
            const auto it = agents.find(e.toBits());
            if (it == agents.end() || it->second.index < 0) {
                return;
            }
            AgentRecord& record = it->second;
            const Vec3 here = crowd->position(record.index);
            const Vec3 velocity = crowd->velocity(record.index);
            a.velocity = velocity;
            if (auto* cc = world.get<CharacterController>(e)) {
                cc->move = {velocity.x, 0.0f, velocity.z};
            } else {
                t.position = here;
                record.lastWritten = t.position;
            }
            const float flatSpeed = std::sqrt(velocity.x * velocity.x + velocity.z * velocity.z);
            if (a.faceMovement && flatSpeed > 0.1f) {
                t.rotation = Quat::fromEuler({0.0f, std::atan2(-velocity.x, -velocity.z), 0.0f});
            }
            if (!a.moving || !record.requested || record.waiting) {
                return;
            }
            if (crowd->lost(record.index)) {
                crowd->stop(record.index);
                record.requested = false;
                a.moving = record.lastMoving = false;
                a.state = "unreachable";
                return;
            }
            // Arrived: at the destination, or as close as it can get.
            const float dx = record.target.x - here.x;
            const float dz = record.target.z - here.z;
            const float stop = std::max(a.stoppingDistance, 0.01f);
            const float left = std::sqrt(dx * dx + dz * dz);
            if (left < record.bestDistance - kProgress) {
                record.bestDistance = left;
                record.stuckTime = 0.0f;
            } else {
                record.stuckTime += dt;
            }
            // Close, but others stand on the spot (a crowd gathering at one point):
            // stop where it is rather than shuffle forever.
            const bool blocked = record.stuckTime >= kStuckTime && left <= stop + a.radius * 4.0f;
            if (left > stop && !blocked) {
                return;
            }
            const bool reached = !record.partial;
            crowd->stop(record.index);
            record.requested = false;
            a.moving = record.lastMoving = false;
            a.state = reached ? "arrived" : "unreachable";
            if (auto* cc = world.get<CharacterController>(e)) {
                cc->move = {};
            }
        });
    }
};

NavWorld::NavWorld() : m_impl(std::make_unique<Impl>()) {}
NavWorld::~NavWorld() = default;

void NavWorld::setMeshSource(MeshSource source) {
    m_impl->mesh.setMeshSource(std::move(source));
}
void NavWorld::update(World& world) {
    m_impl->mesh.update(world);
}
void NavWorld::step(World& world, float dt) {
    m_impl->step(world, dt);
}
void NavWorld::clear() {
    m_impl->clear();
}

std::optional<std::vector<Vec3>> NavWorld::findPath(Vec3 from, Vec3 to) const {
    return m_impl->mesh.findPath(from, to);
}

std::optional<Vec3> NavWorld::nearestPoint(Vec3 point, float range) const {
    Vec3 snapped;
    if (m_impl->mesh.nearest(point, range, &snapped) == 0) {
        return std::nullopt;
    }
    return snapped;
}

std::optional<Vec3> NavWorld::randomPoint(Vec3 center, float radius) const {
    return m_impl->mesh.randomPoint(center, radius);
}

bool NavWorld::ready() const {
    return m_impl->mesh.ready();
}
int NavWorld::tileCount() const {
    return m_impl->mesh.tileCount();
}
int NavWorld::tileBuilds() const {
    return m_impl->mesh.tileBuilds();
}
MeshData NavWorld::debugMesh() const {
    return m_impl->mesh.debugMesh();
}

} // namespace splitter
