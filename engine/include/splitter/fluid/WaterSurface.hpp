#pragma once
// Triangles for the surface of a Water. See FluidSurface.hpp for free liquid.

#include "splitter/core/Math3D.hpp"
#include "splitter/fluid/FluidSurface.hpp"

namespace splitter {

struct WaterBody;

/// A box around everything that buildWaterSurface() would make.
Aabb waterSurfaceBounds(const WaterBody& water);

/// The surface of a body of water in world space, waves and all. Its normals face
/// up. It reaches a little into the shore, so that the ground cuts it where they
/// meet. `ahead` moves the swell on, in seconds.
void buildWaterSurface(const WaterBody& water, float ahead, FluidMesh& mesh);

/// A side view of a 2D body of water, from its ground to its surface. The normals' z
/// is as in FluidMesh: 0 at the surface, 1 inside.
void buildWaterSection(const WaterBody& water, float ahead, FluidMesh& mesh);

} // namespace splitter
