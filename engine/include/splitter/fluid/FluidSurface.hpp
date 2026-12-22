#pragma once
// Wraps a smooth skin around the particles of a liquid, for drawing.

#include "splitter/core/Math3D.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace splitter {

/// Triangles around (3D) or filling (2D) a liquid.
struct FluidMesh {
    std::vector<Vec3> positions;
    /// Facing out of the liquid. In 2D their z is how far inside a point is: 0
    /// at the edge and 1 where it is a particle's width deep.
    std::vector<Vec3> normals;
    /// How the liquid moves at each vertex.
    std::vector<Vec3> flows;
    std::vector<std::uint32_t> indices;

    void clear() {
        positions.clear();
        normals.clear();
        flows.clear();
        indices.clear();
    }
};

/// Builds the skin of particles that keep `spacing` apart (Zhu and Bridson,
/// 2005). `detail` is how many cells to a particle's width: more is smoother
/// and slower. Particles closer than about 1.5 spacings share a skin.
void buildFluidSurface(std::span<const Vec3> positions, std::span<const Vec3> velocities,
                       float spacing, float detail, bool twoD, FluidMesh& mesh);

} // namespace splitter
