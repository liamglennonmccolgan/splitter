#include "splitter/nav/Navigation.hpp"

#include "nav/NavMesh.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/physics/Physics.hpp"

#include <DetourCommon.h>
#include <DetourCrowd.h>

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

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

using nav::flatDistance;
using nav::kMaxPath;
using nav::kSnapSideways;
using nav::toVec3;

/// An agent moved by something else farther than this is placed again
/// instead of sliding its path along.
constexpr float kTeleportDistance = 1.5f;
/// Shortest time between re-plans after the navmesh changes, in seconds.
constexpr float kReplanInterval = 0.25f;
/// An agent near its destination that gets no closer than kProgress meters in
/// kStuckTime seconds is done: something (usually other agents) is in the way.
constexpr float kProgress = 0.05f;
constexpr float kStuckTime = 1.0f;

struct AgentRecord {
    int index = -1;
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

struct CrowdDeleter {
    void operator()(dtCrowd* p) const { dtFreeCrowd(p); }
};

} // namespace

struct NavWorld::Impl {
    nav::NavMesh mesh;
    std::unique_ptr<dtCrowd, CrowdDeleter> crowd;
    int crowdCapacity = 0;
    float crowdRadius = 0.0f;
    int crowdGeneration = -1;
    std::unordered_map<std::uint64_t, AgentRecord> agents;

    void clear() {
        crowd.reset();
        crowdCapacity = 0;
        crowdRadius = 0.0f;
        agents.clear();
        mesh.clear();
    }

    // --- Agents ---------------------------------------------------------------------------

    void ensureCrowd(int wantedAgents, float wantedRadius) {
        if (mesh.detour() == nullptr) {
            return;
        }
        if (crowd && crowdGeneration == mesh.generation() && wantedAgents <= crowdCapacity &&
            wantedRadius <= crowdRadius) {
            return;
        }
        if (wantedAgents > crowdCapacity) {
            crowdCapacity = std::max({64, wantedAgents, crowdCapacity * 2});
        }
        crowdRadius = std::max(wantedRadius, crowdRadius);
        crowd.reset(dtAllocCrowd());
        if (!crowd || !crowd->init(crowdCapacity, crowdRadius, mesh.detour())) {
            log::error("Could not create the crowd for {} agents", crowdCapacity);
            crowd.reset();
            crowdCapacity = 0;
            return;
        }
        *crowd->getEditableFilter(0) = mesh.filter();
        crowdGeneration = mesh.generation();
        // Detour's default looks 2.5 s ahead, which makes agents crawl toward a
        // destination next to a wall; 1 s still steers smoothly around others.
        dtObstacleAvoidanceParams avoidance = *crowd->getObstacleAvoidanceParams(0);
        avoidance.horizTime = 1.0f;
        crowd->setObstacleAvoidanceParams(0, &avoidance);
        for (auto& [id, agent] : agents) {
            agent.index = -1; // placed again in syncAgents
        }
    }

    static dtCrowdAgentParams paramsFor(const NavAgent& a) {
        dtCrowdAgentParams p{};
        p.radius = a.radius;
        p.height = a.height;
        p.maxAcceleration = a.acceleration;
        p.maxSpeed = a.speed;
        p.collisionQueryRange = a.radius * 12.0f;
        p.pathOptimizationRange = a.radius * 30.0f;
        p.separationWeight = 2.0f;
        p.updateFlags = DT_CROWD_ANTICIPATE_TURNS | DT_CROWD_OPTIMIZE_VIS | DT_CROWD_OPTIMIZE_TOPO;
        if (a.avoidOthers) {
            p.updateFlags |= DT_CROWD_OBSTACLE_AVOIDANCE | DT_CROWD_SEPARATION;
        }
        p.obstacleAvoidanceType = 0;
        p.queryFilterType = 0;
        return p;
    }

    void request(AgentRecord& record, NavAgent& a) {
        record.requested = false;
        Vec3 target;
        dtPolyRef ref = mesh.nearest(a.destination, kSnapSideways, &target);
        const dtCrowdAgent* ag = record.index >= 0 ? crowd->getAgent(record.index) : nullptr;
        if (ref == 0 || ag == nullptr || ag->state != DT_CROWDAGENT_STATE_WALKING) {
            a.state = "unreachable";
            a.moving = false;
            return;
        }
        // Find out now whether the destination can be reached. If not, aim at the
        // closest reachable point instead, so the agent walks there and stops.
        std::vector<dtPolyRef> polys(kMaxPath);
        int polyCount = 0;
        const float t[3] = {target.x, target.y, target.z};
        // The agent's polygon may be gone if its tile was just rebuilt; find it again.
        dtPolyRef startRef = ag->corridor.getFirstPoly();
        float start[3];
        dtVcopy(start, ag->npos);
        if (!mesh.query()->isValidPolyRef(startRef, &mesh.filter())) {
            Vec3 snapped;
            startRef = mesh.nearest(toVec3(ag->npos), kSnapSideways, &snapped);
            start[0] = snapped.x;
            start[1] = snapped.y;
            start[2] = snapped.z;
        }
        mesh.query()->findPath(startRef, ref, start, t, &mesh.filter(), polys.data(), &polyCount,
                               kMaxPath);
        record.partial = polyCount == 0 || polys[static_cast<std::size_t>(polyCount - 1)] != ref;
        if (record.partial && polyCount > 0) {
            float closest[3];
            ref = polys[static_cast<std::size_t>(polyCount - 1)];
            mesh.query()->closestPointOnPoly(ref, t, closest, nullptr);
            target = toVec3(closest);
        }
        const float goal[3] = {target.x, target.y, target.z};
        if (polyCount == 0 || !crowd->requestMoveTarget(record.index, ref, goal)) {
            a.state = "unreachable";
            a.moving = false;
            return;
        }
        record.requested = true;
        record.target = target;
        record.version = mesh.version();
        record.sincePlan = 0.0f;
        record.bestDistance = 1e30f;
        record.stuckTime = 0.0f;
        a.state = "moving";
    }

    void step(World& world, float dt) {
        int count = 0;
        float maxRadius = 0.0f;
        world.each<NavAgent, Transform3D>([&](Entity, NavAgent& a, Transform3D&) {
            ++count;
            maxRadius = std::max(maxRadius, a.radius);
        });
        if (count == 0) {
            for (auto& [id, agent] : agents) {
                if (crowd && agent.index >= 0) {
                    crowd->removeAgent(agent.index);
                }
            }
            agents.clear();
            return;
        }
        mesh.update(world);
        ensureCrowd(count, maxRadius);
        if (!crowd) {
            return;
        }
        // NavArea costs may have changed.
        *crowd->getEditableFilter(0) = mesh.filter();

        // Add, place, and command agents.
        std::unordered_set<std::uint64_t> seen;
        world.each<NavAgent, Transform3D>([&](Entity e, NavAgent& a, Transform3D& t) {
            const std::uint64_t id = e.toBits();
            seen.insert(id);
            AgentRecord& record = agents[id];
            const bool paramsChanged =
                record.radius != a.radius || record.height != a.height || record.speed != a.speed ||
                record.acceleration != a.acceleration || record.avoidOthers != a.avoidOthers;
            const bool driven = world.has<CharacterController>(e);
            if (record.index >= 0) {
                if (paramsChanged) {
                    const dtCrowdAgentParams p = paramsFor(a);
                    crowd->updateAgentParameters(record.index, &p);
                }
                // Follow moves made by physics (driven agents) or by game code (teleports).
                dtCrowdAgent* ag = crowd->getEditableAgent(record.index);
                const Vec3 pos = t.position;
                if (driven || distance(pos, record.lastWritten) > 1e-4f) {
                    if (distance(pos, toVec3(ag->npos)) > kTeleportDistance ||
                        ag->state != DT_CROWDAGENT_STATE_WALKING) {
                        crowd->removeAgent(record.index);
                        record.index = -1;
                    } else {
                        const float p[3] = {pos.x, pos.y, pos.z};
                        ag->corridor.movePosition(p, mesh.query(), &mesh.filter());
                        dtVcopy(ag->npos, ag->corridor.getPos());
                    }
                }
            }
            if (record.index < 0) {
                const dtCrowdAgentParams p = paramsFor(a);
                const float pos[3] = {t.position.x, t.position.y, t.position.z};
                record.index = crowd->addAgent(pos, &p);
                if (record.index < 0) {
                    return;
                }
                record.lastWritten = t.position;
                // Re-issue the current order, if any, from the new place.
                record.lastMoving = false;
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
                request(record, a);
            } else if (!a.moving && record.lastMoving) {
                crowd->resetMoveTarget(record.index);
                record.requested = false;
                if (a.state == "moving") {
                    a.state = "idle";
                }
            }
            record.lastMoving = a.moving;
            record.lastDestination = a.destination;
        });
        for (auto it = agents.begin(); it != agents.end();) {
            if (seen.contains(it->first)) {
                ++it;
            } else {
                if (it->second.index >= 0) {
                    crowd->removeAgent(it->second.index);
                }
                it = agents.erase(it);
            }
        }

        crowd->update(dt, nullptr);

        // Write results back.
        world.each<NavAgent, Transform3D>([&](Entity e, NavAgent& a, Transform3D& t) {
            const auto it = agents.find(e.toBits());
            if (it == agents.end() || it->second.index < 0) {
                return;
            }
            AgentRecord& record = it->second;
            const dtCrowdAgent* ag = crowd->getAgent(record.index);
            const Vec3 velocity = toVec3(ag->vel);
            a.velocity = velocity;
            if (auto* cc = world.get<CharacterController>(e)) {
                cc->move = {velocity.x, 0.0f, velocity.z};
            } else {
                t.position = toVec3(ag->npos);
                record.lastWritten = t.position;
            }
            const float flatSpeed = std::sqrt(velocity.x * velocity.x + velocity.z * velocity.z);
            if (a.faceMovement && flatSpeed > 0.1f) {
                t.rotation = Quat::fromEuler({0.0f, std::atan2(-velocity.x, -velocity.z), 0.0f});
            }
            if (!a.moving || !record.requested) {
                return;
            }
            if (ag->targetState == DT_CROWDAGENT_TARGET_FAILED) {
                crowd->resetMoveTarget(record.index);
                record.requested = false;
                a.moving = record.lastMoving = false;
                a.state = "unreachable";
                return;
            }
            // Arrived: at the destination, or as close as it can get.
            const Vec3 here = toVec3(ag->npos);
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
            crowd->resetMoveTarget(record.index);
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
