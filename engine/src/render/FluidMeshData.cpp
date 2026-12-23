// Compiled with the fluid solvers, which are optimized in Debug builds too: this
// goes over every vertex of a moving liquid in every frame.
#include "render/FluidMeshData.hpp"

namespace splitter::detail {

MeshData meshDataOf(const FluidMesh& mesh) {
    MeshData data;
    const std::size_t count = mesh.positions.size();
    data.vertices.resize(count);
    Aabb bounds;
    for (std::size_t i = 0; i < count; ++i) {
        const Vec3 position = mesh.positions[i];
        const Vec3 flow = mesh.flows[i];
        data.vertices[i] = {position, mesh.normals[i], {flow.x, flow.z}};
        bounds.add(position);
    }
    data.bounds = bounds;
    data.indices = mesh.indices;
    return data;
}

} // namespace splitter::detail
