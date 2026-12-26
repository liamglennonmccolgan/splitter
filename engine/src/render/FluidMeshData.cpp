// Compiled with the fluid solvers, which are optimized in Debug builds too: this
// goes over every vertex of a moving liquid in every frame.
#include "render/FluidMeshData.hpp"

namespace splitter::detail {

void toMeshData(FluidMesh& mesh, MeshData& data) {
    data.vertices.resize(mesh.positions.size());
    // Plain pointers, because Debug builds on Windows check every access to a vector.
    const Vec3* const positions = mesh.positions.data();
    const Vec3* const normals = mesh.normals.data();
    const Vec3* const flows = mesh.flows.data();
    Vertex3D* const vertices = data.vertices.data();
    Aabb bounds;
    for (std::size_t i = 0; i < data.vertices.size(); ++i) {
        vertices[i] = {positions[i], normals[i], {flows[i].x, flows[i].z}};
        bounds.add(positions[i]);
    }
    data.bounds = bounds;
    data.indices.swap(mesh.indices);
}

} // namespace splitter::detail
