#pragma once
// Runs the hyperspace each fixed step: spins HyperShapes, moves HyperBodies
// between cells, and re-centers the world on the observer's cell.

#include "splitter/core/Math3D.hpp"
#include "splitter/ecs/Entity.hpp"
#include "splitter/ndim/HyperSpace.hpp"
#include "splitter/ndim/Wormhole.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace splitter {

class World;

/// A rigid change the system made to an entity's Transform3D, beyond the
/// motion that put it there: new = jump * old. Velocities and anything else
/// carried with the body should be turned by it too.
struct HyperJump {
    Entity entity;
    Mat4 jump;
};

/// What one step did.
struct HyperStepResult {
    /// The view moved to another cell: every body was re-centered. `rebase`
    /// maps old world coordinates to new ones (cameras that follow the
    /// observer should be turned by it).
    bool rebased = false;
    Mat4 rebase;
    /// The observer was carried through a face or a wormhole (it is also in
    /// `jumps`). Cameras that follow it turn by `observerJump`, which equals
    /// `rebase` when the view moved.
    bool observerJumped = false;
    Mat4 observerJump;
    std::vector<HyperJump> jumps;
};

class HyperSystem {
public:
    /// Spins shapes by `dt` seconds, then syncs bodies (see HyperBody).
    HyperStepResult step(World& world, float dt);
    /// Syncs bodies without crossing faces or spinning: for edits while the
    /// game is paused (the editor).
    void sync(World& world);

    /// Wormholes also work without one: a scene with Wormhole components and
    /// no HyperStructure is an ordinary 3D world, one boundless cell 0 whose
    /// frame is the world.
    ///
    /// The current hyperspace, or nullptr when the scene has no
    /// HyperStructure (or its shape is not rank 3 or 4).
    [[nodiscard]] const ndim::HyperSpace* space() const { return m_space.get(); }
    /// The entity with the HyperStructure in use.
    [[nodiscard]] Entity structure() const { return m_structure; }
    [[nodiscard]] std::uint32_t viewCell() const { return m_viewCell; }
    /// The cells laid out around the view cell this step.
    [[nodiscard]] const std::vector<ndim::CellPlacement>& placements() const {
        return m_placements;
    }
    /// Where cell `cell`'s frame is in the world: its placement, or a spot
    /// far out of sight for a cell that is not laid out.
    [[nodiscard]] Mat4 cellToWorld(std::uint32_t cell) const;
    /// Whether the cell is laid out around the view cell (and so visible).
    [[nodiscard]] bool cellShown(std::uint32_t cell) const;

    /// The wormholes made by pairs of Wormhole components, as of the last
    /// step or sync, and the two mouth entities of each.
    [[nodiscard]] const std::vector<ndim::Wormhole>& wormholes() const { return m_wormholes; }
    [[nodiscard]] const std::vector<std::array<Entity, 2>>& wormholeMouths() const {
        return m_wormholeMouths;
    }
    /// The wormhole a mouth entity belongs to, and which end it is; nullptr
    /// if it is not part of a pair.
    [[nodiscard]] const ndim::Wormhole* wormholeOf(Entity mouth, std::size_t* end = nullptr) const;

    /// Puts a body in `cell` at `position` (its frame) and moves its
    /// Transform3D there at once. False if there is no space or the cell
    /// does not exist.
    bool place(World& world, Entity entity, std::uint32_t cell, Vec3 position,
               std::optional<Quat> rotation = std::nullopt);

    /// The entity a following camera looks from: the HyperStructure's
    /// observer, or in an ordinary 3D world (no HyperStructure) the entity
    /// set by setFollowed. Null if none.
    [[nodiscard]] Entity observer(const World& world) const;
    /// In an ordinary 3D world, the entity camera rigs follow (the Game sets
    /// it each step): its jumps through wormholes are reported as
    /// observerJump, and the eye is traced from it.
    void setFollowed(Entity entity) { m_followed = entity; }

    /// Forgets all state (a new scene).
    void reset();

private:
    struct BodyRecord {
        Vec3 worldPosition;
        Quat worldRotation;
        int cell = 0;
        Vec3 localPosition;
        Quat localRotation;
    };

    void refreshSpace(World& world);
    void layout(std::uint32_t center, int depth);
    HyperStepResult update(World& world, float dt, bool allowCrossing);
    void rebuildWormholes(World& world);
    void updateBorderless(World& world, bool allowCrossing, HyperStepResult& result);

    std::unique_ptr<ndim::HyperSpace> m_space;
    std::string m_shapeName;
    float m_edgeLength = 0.0f;
    Entity m_structure;
    std::uint32_t m_viewCell = 0;
    int m_viewDepth = -1;
    std::vector<ndim::CellPlacement> m_placements;
    std::vector<int> m_placementOfCell;
    std::unordered_map<std::uint64_t, BodyRecord> m_bodies;
    std::vector<ndim::Wormhole> m_wormholes;
    std::vector<std::array<Entity, 2>> m_wormholeMouths;
    /// Ordinary 3D worlds: where each root entity was last step.
    std::unordered_map<std::uint64_t, Vec3> m_free;
    Entity m_followed;
};

} // namespace splitter
