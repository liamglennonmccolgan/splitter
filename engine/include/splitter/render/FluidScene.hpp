#pragma once
// Draws the liquids of a FluidSystem: a skin around the particles of a Fluid,
// and the surface of a Water, as their LiquidSurface says they look.

#include "splitter/fluid/FluidSurface.hpp"
#include "splitter/render/Renderer2D.hpp"
#include "splitter/render/Renderer3D.hpp"

#include <cstdint>
#include <map>
#include <vector>

namespace splitter {

class FluidSystem;
class World;

class FluidScene {
public:
    /// Call between Renderer3D::beginFrame and endFrame. `alpha` blends from the
    /// previous simulation step (0) to this one (1), and `seconds` moves ripples.
    /// With the camera inside a liquid, sets fog of its color.
    void draw3D(World& world, const FluidSystem& fluids, Renderer3D& renderer, float alpha,
                double seconds);
    /// Call between Renderer2D::beginFrame and endFrame.
    void draw2D(World& world, const FluidSystem& fluids, Renderer2D& renderer, float alpha);
    /// Frees everything on the GPU. Call before the renderer goes.
    void releaseMeshes() { m_built.clear(); }

private:
    struct Built {
        Mesh mesh;
        MeshData spare; ///< the memory of the mesh before, for the next one
        /// What it was built from.
        std::vector<Vec3> positions;
        float detail = 0.0f;
        std::uint64_t revision = 0;
        Vec3 corner;
        Vec3 axisX;
        bool seen = false;
    };

    /// Particles between the last two steps, in m_positions.
    void blend(const class ParticleFluid& particles, float alpha);

    std::map<std::uint64_t, Built> m_built;
    FluidMesh m_mesh;
    std::vector<Vec3> m_positions;
};

} // namespace splitter
