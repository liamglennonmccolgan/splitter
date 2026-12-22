#pragma once
// A body of water as a grid of columns: pools, lakes, rivers, floods. It has
// waves and currents, runs downhill, and floods and drains land, but has only
// one surface over each spot, so it cannot splash up or pour through the air.
//
// Solves the shallow water equations. Volume is kept exactly. In 2D games the
// grid is a single row along X.

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace splitter {

/// What happens at the sides of a body of water.
enum class WaterEdges : std::uint8_t {
    Walls, ///< closed: water stays in
    Open,  ///< water that reaches a side is gone
    Level, ///< more water lies beyond, which keeps it at its level
};

class WaterGrid {
public:
    /// What the water is like at a spot.
    struct Sample {
        bool wet = false;
        /// Height of the surface, and how deep it is there.
        float surface = 0.0f;
        float depth = 0.0f;
        float flowX = 0.0f;
        float flowZ = 0.0f;
        /// Slope of the surface.
        float slopeX = 0.0f;
        float slopeZ = 0.0f;
    };

    /// Starts over, dry, with flat ground at `ground`.
    void resize(int cellsX, int cellsZ, float cellSize, float ground);

    [[nodiscard]] int cellsX() const { return m_x; }
    [[nodiscard]] int cellsZ() const { return m_z; }
    [[nodiscard]] float cellSize() const { return m_cellSize; }
    [[nodiscard]] std::size_t cellCount() const { return m_depth.size(); }
    [[nodiscard]] std::size_t index(int x, int z) const {
        return static_cast<std::size_t>(z) * static_cast<std::size_t>(m_x) +
               static_cast<std::size_t>(x);
    }

    WaterEdges edges = WaterEdges::Walls;
    /// Height that `WaterEdges::Level` keeps to.
    float level = 0.0f;
    /// How soon waves and currents die down. 0 is never, 1 about a second.
    float damping = 0.1f;

    /// Fills every column whose ground is lower up to a height.
    void fillTo(float height);
    void setGround(std::size_t cell, float height);
    void setDepth(std::size_t cell, float depth);
    /// Moves everything up.
    void lift(float height);
    [[nodiscard]] float ground(std::size_t cell) const { return m_ground[cell]; }
    [[nodiscard]] float depth(std::size_t cell) const { return m_depth[cell]; }
    /// Height of the surface, raised by what floats in it.
    [[nodiscard]] float surface(std::size_t cell) const {
        return m_ground[cell] + m_depth[cell] + m_displaced[cell];
    }
    /// How much of that is water pushed aside by things in it.
    [[nodiscard]] float displaced(std::size_t cell) const { return m_displaced[cell]; }
    /// Deep enough to count as water rather than a wet spot.
    [[nodiscard]] bool wet(std::size_t cell) const {
        return m_depth[cell] + m_displaced[cell] > dryDepth() && m_depth[cell] > 0.0f;
    }
    [[nodiscard]] float dryDepth() const { return 0.01f * m_cellSize; }
    [[nodiscard]] float flowX(std::size_t cell) const;
    [[nodiscard]] float flowZ(std::size_t cell) const;

    /// Water at a spot, measured from the corner of the grid.
    [[nodiscard]] Sample sample(float x, float z) const;
    /// All the water there is, in cubic meters.
    [[nodiscard]] double volume() const;

    /// Adds water (or takes it, if negative) spread around a spot. Returns how
    /// much, since no more can be taken than there is.
    float addVolume(float x, float z, float radius, float volume);
    /// Changes how fast water around a spot flows.
    void push(float x, float z, float radius, float flowX, float flowZ);

    /// Room that things in the water take up, as a height per column: clear it,
    /// add each thing, and the next step() pushes the water aside.
    void clearDisplaced();
    void displace(std::size_t cell, float height) { m_displaceTo[cell] += height; }

    void step(float dt, float gravity);

    /// True once the water has come to rest. step() then does nothing until
    /// something changes.
    [[nodiscard]] bool calm() const { return m_quietSteps > kQuietSteps; }
    void wake() { m_quietSteps = 0; }
    /// Changes whenever the surface does.
    [[nodiscard]] std::uint64_t revision() const { return m_revision; }

    /// Everything that moves, for save games: depths, then flows.
    [[nodiscard]] std::span<const float> depths() const { return m_depth; }
    [[nodiscard]] std::span<const float> flowsX() const { return m_flowX; }
    [[nodiscard]] std::span<const float> flowsZ() const { return m_flowZ; }
    /// False if the sizes do not match this grid.
    bool restore(std::span<const float> depths, std::span<const float> flowsX,
                 std::span<const float> flowsZ);

private:
    static constexpr int kQuietSteps = 60;

    void substep(float dt, float gravity, float deepest);
    void advect(float dt);
    void moveWater(float dt, float deepest);
    void accelerate(float dt, float gravity);
    void treatEdges(float dt, float gravity);
    /// Faces are between columns: flowX has one more per row than there are columns.
    [[nodiscard]] std::size_t faceX(int x, int z) const {
        return static_cast<std::size_t>(z) * static_cast<std::size_t>(m_x + 1) +
               static_cast<std::size_t>(x);
    }
    [[nodiscard]] float sampleFlowX(float x, float z) const;
    [[nodiscard]] float sampleFlowZ(float x, float z) const;

    int m_x = 0;
    int m_z = 0;
    float m_cellSize = 1.0f;
    std::vector<float> m_ground;
    std::vector<float> m_depth;
    std::vector<float> m_displaced;
    std::vector<float> m_displaceTo;
    std::vector<float> m_flowX;
    std::vector<float> m_flowZ;
    std::vector<float> m_nextX;
    std::vector<float> m_nextZ;
    std::vector<float> m_share; ///< of its outflow that a column can afford
    std::vector<float> m_depthBefore;
    int m_quietSteps = 0;
    std::uint64_t m_revision = 0;
};

} // namespace splitter
