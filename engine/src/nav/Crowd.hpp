#pragma once
// Agents that walk over the navmesh and around each other (private to engine/src/nav).
//
// This is dtCrowd from DetourCrowd (zlib license, copyright Mikko Mononen), altered: it
// uses that library's path corridors, wall search, and velocity sampling, but works on
// many agents at once on several threads, finds each agent's nearest neighbors rather
// than the first 32 it meets, takes whole paths instead of refining them over many
// steps, and leaves agents alone that stand among others standing. The result does not
// depend on the number of threads.

#include "splitter/core/Math3D.hpp"

#include <DetourLocalBoundary.h>
#include <DetourNavMesh.h>
#include <DetourNavMeshQuery.h>
#include <DetourObstacleAvoidance.h>
#include <DetourPathCorridor.h>

#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

namespace splitter::nav {

class Crowd {
public:
    struct Params {
        float radius = 0.4f;
        float height = 1.8f;
        float speed = 4.0f;
        float acceleration = 16.0f;
        bool avoidOthers = true;
    };

    enum class Plan {
        Reached,     ///< the path ends at the destination
        Partial,     ///< it ends as close as one can get
        Unreachable, ///< there is no navmesh here or near the destination
    };
    struct Order {
        int agent = -1;
        Vec3 destination;
        // Filled in by plan():
        Plan result = Plan::Unreachable;
        Vec3 target; ///< where the path ends
    };

    /// `reach` is how far from the navmesh an agent may be put, in meters.
    Crowd(const dtNavMesh* mesh, const dtQueryFilter& filter, float reach);

    /// The filter's costs may have changed.
    void setFilter(const dtQueryFilter& filter) { m_filter = filter; }

    /// Puts an agent on the navmesh near `position`. The number it gets stays its own
    /// until it is removed.
    int add(Vec3 position, const Params& params);
    void remove(int agent);
    void setParams(int agent, const Params& params) { at(agent).params = params; }

    /// Whether the agent is on the navmesh.
    [[nodiscard]] bool placed(int agent) const { return at(agent).placed; }
    [[nodiscard]] Vec3 position(int agent) const { return at(agent).position; }
    [[nodiscard]] Vec3 velocity(int agent) const { return at(agent).velocity; }
    /// Slides an agent over the navmesh to a place nearby.
    void move(int agent, Vec3 position);

    /// Finds a path for each order and sends its agent along it. An agent may only have
    /// one order.
    void plan(std::span<Order> orders);
    void stop(int agent);
    /// The way to the target was lost when the navmesh changed, and there is no other.
    [[nodiscard]] bool lost(int agent) const { return at(agent).lost; }

    void step(float dt);

private:
    static constexpr std::size_t kNeighbors = 6;
    static constexpr int kCorners = 4;

    struct Agent {
        bool active = false;
        bool placed = false;
        bool walking = false; ///< has a path to follow
        bool lost = false;
        Params params;
        Vec3 position;
        Vec3 velocity;
        Vec3 wanted;  ///< velocity that follows the path
        Vec3 planned; ///< the same, around others and walls
        Vec3 shift;
        float wantedSpeed = 0.0f;
        /// Seconds of hardly moving while walking, less those of moving since.
        float heldUp = 0.0f;

        dtPathCorridor corridor;
        dtLocalBoundary walls;
        dtPolyRef targetPoly = 0;
        Vec3 target;
        bool replan = false;
        float sincePlan = 0.0f;
        float sinceShortcut = 0.0f;

        std::array<int, kNeighbors> neighbors{};
        std::size_t neighborCount = 0;
        std::array<float, 3 * kCorners> corners{};
        std::array<unsigned char, kCorners> cornerFlags{};
        std::array<dtPolyRef, kCorners> cornerPolys{};
        int cornerCount = 0;
    };

    /// What a thread needs to work on agents: Detour's searches keep notes.
    struct Tools {
        dtNavMeshQuery query;
        dtObstacleAvoidanceQuery avoidance;
        std::vector<dtPolyRef> path;
    };

    [[nodiscard]] Agent& at(int agent) { return *m_agents[static_cast<std::size_t>(agent)]; }
    [[nodiscard]] const Agent& at(int agent) const {
        return *m_agents[static_cast<std::size_t>(agent)];
    }
    /// Calls `body(tools, i)` for 0..count, on several threads.
    template <typename Body> void each(std::size_t count, std::size_t grain, const Body& body);
    std::unique_ptr<Tools> takeTools();
    void returnTools(std::unique_ptr<Tools> tools);

    /// The polygon near a place, or 0, and the place on it.
    dtPolyRef snap(const dtNavMeshQuery& query, Vec3 point, Vec3 reach, Vec3& snapped) const;
    void planOne(Tools& tools, Order& order);
    void checkPath(Tools& tools, Agent& agent, float dt);
    void sortIntoCells();
    void findNeighbors(Agent& agent, int self);
    void steer(Tools& tools, Agent& agent, float dt);
    void avoid(Tools& tools, Agent& agent) const;
    void keepApart(Agent& agent, int self) const;
    /// Whether an agent held up for long squeezes past this one, which stands still.
    [[nodiscard]] static bool squeezesPast(const Agent& agent, const Agent& other);

    const dtNavMesh* m_mesh;
    dtQueryFilter m_filter;
    Vec3 m_placing; ///< how far to search for the navmesh around an agent
    std::vector<std::unique_ptr<Agent>> m_agents;
    std::vector<int> m_free;
    std::vector<int> m_active; ///< placed agents, during step()

    std::mutex m_toolsLock;
    std::vector<std::unique_ptr<Tools>> m_tools;

    /// Agents sorted by the square of ground they stand on, to find those nearby.
    struct Standing {
        Vec3 position;
        float height;
        int cellX, cellZ;
        int agent;
    };
    std::vector<Standing> m_standing;
    std::vector<std::uint32_t> m_cellStart;
    float m_cellSize = 1.0f;
};

} // namespace splitter::nav
