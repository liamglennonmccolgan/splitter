#pragma once
// Private: the surface of a liquid as a mesh for Renderer3D.

#include "splitter/fluid/FluidSurface.hpp"
#include "splitter/render/Mesh.hpp"

namespace splitter::detail {

/// The liquid's flow goes where other meshes have their texture coordinates.
MeshData meshDataOf(const FluidMesh& mesh);

} // namespace splitter::detail
