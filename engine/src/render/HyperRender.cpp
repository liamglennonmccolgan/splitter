#include "render/HyperRender.hpp"

#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/ndim/Components.hpp"
#include "splitter/ndim/HyperSystem.hpp"
#include "splitter/ndim/Polytope.hpp"
#include "splitter/ndim/Projection.hpp"
#include "splitter/render/RenderSystem3D.hpp"
#include "splitter/render/Renderer3D.hpp"

#include <algorithm>
#include <cmath>

namespace splitter {

namespace {

Color mix(Color a, Color b, float t) {
    return {lerp(a.r, b.r, t), lerp(a.g, b.g, t), lerp(a.b, b.b, t), lerp(a.a, b.a, t)};
}

/// The cylinder primitive (1 m tall, 0.5 m radius, along Y) stretched from a to b.
Mat4 segment(Vec3 a, Vec3 b, float radius) {
    const Vec3 d = b - a;
    const float len = length(d);
    if (len <= 1e-6f) {
        return Mat4::scaling({0.0f, 0.0f, 0.0f});
    }
    const Vec3 dir = d / len;
    Quat q;
    const float c = dot(kUp, dir);
    if (c < -0.9999f) {
        q = Quat::axisAngle(kRight, kPi);
    } else if (c < 0.9999f) {
        q = Quat::axisAngle(normalize(cross(kUp, dir)), std::acos(c));
    }
    return Mat4::trs((a + b) * 0.5f, q, {2.0f * radius, len, 2.0f * radius});
}

/// Vertices of a shape after its rotation, offset, and projection to 3D, and
/// the polytope those vertices belong to (a slice is a new polytope).
struct ShapeIn3D {
    ndim::Polytope sliced; // only used for slices
    const ndim::Polytope* polytope = nullptr;
    ndim::Projected3D points;
};

ShapeIn3D projectShape(const ndim::Polytope& shape, const HyperShape& hs) {
    ShapeIn3D out;
    const std::size_t n = shape.dimension;
    const double size = std::max(static_cast<double>(hs.size), 1e-6);
    const ndim::MatN rotation = ndim::rotationFromAngles(n, hs.angles);
    ndim::VecN offset(n);
    for (std::size_t i = 0; i < n && i < hs.offset.size(); ++i) {
        offset[i] = static_cast<double>(hs.offset[i]);
    }
    if (hs.projection == "slice" && n >= 2) {
        ndim::Polytope moved = shape.transformed(rotation * ndim::MatN::scaling(n, size), offset);
        out.sliced = ndim::slice(moved, ndim::VecN::axis(n, n - 1), static_cast<double>(hs.slice));
        out.polytope = &out.sliced;
        out.points = ndim::projectPerspective(out.sliced.vertices,
                                              static_cast<double>(hs.viewDistance) * size, size);
        std::fill(out.points.depth.begin(), out.points.depth.end(), 0.0f);
        return out;
    }
    std::vector<ndim::VecN> moved;
    moved.reserve(shape.vertices.size());
    for (const ndim::VecN& v : shape.vertices) {
        moved.push_back(rotation * (v * size) + offset);
    }
    out.polytope = &shape;
    if (hs.projection == "orthographic") {
        out.points = ndim::projectOrthographic(moved, size);
    } else {
        out.points =
            ndim::projectPerspective(moved, static_cast<double>(hs.viewDistance) * size, size);
    }
    return out;
}

MeshData faceMesh(const ndim::Polytope& polytope, const std::vector<Vec3>& points) {
    MeshData mesh;
    const ndim::FaceTriangles tris = ndim::triangulateFaces(polytope, true);
    for (std::size_t t = 0; t + 2 < tris.indices.size(); t += 3) {
        const Vec3 a = points[tris.indices[t]];
        const Vec3 b = points[tris.indices[t + 1]];
        const Vec3 c = points[tris.indices[t + 2]];
        Vec3 normal = cross(b - a, c - a);
        normal = lengthSquared(normal) > 1e-12f ? normalize(normal) : kUp;
        const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
        mesh.vertices.push_back({a, normal, {}});
        mesh.vertices.push_back({b, normal, {}});
        mesh.vertices.push_back({c, normal, {}});
        mesh.indices.insert(mesh.indices.end(), {base, base + 1, base + 2});
    }
    return mesh;
}

void drawShapes(World& world, HyperFrame& frame, RenderAssets3D& assets, float alpha,
                std::vector<std::uint64_t>& keep) {
    const Model* cylinder = nullptr;
    const Model* sphere = nullptr;
    world.each<HyperShape, Transform3D>([&](Entity e, HyperShape& hs, Transform3D&) {
        if (!hs.visible) {
            return;
        }
        const auto shape = ndim::shapes::shared(hs.shape);
        if (!shape || shape->empty()) {
            return;
        }
        const Mat4 world3 = blendedMatrix(world, e, alpha);
        const ShapeIn3D in3d = projectShape(*shape, hs);
        const ndim::Polytope& poly = *in3d.polytope;
        const std::vector<Vec3>& pts = in3d.points.points;
        if (pts.empty()) {
            return;
        }
        Material3D material;
        material.unlit = hs.unlit;
        material.castShadows = false;
        if (hs.showEdges) {
            cylinder = cylinder != nullptr ? cylinder : assets.model("cylinder");
            if (cylinder != nullptr) {
                for (const auto& [a, b] : poly.edges()) {
                    const float depth = 0.5f * (in3d.points.depth[a] + in3d.points.depth[b]);
                    material.color =
                        mix(hs.farEdgeColor, hs.edgeColor, clamp(0.5f + 0.5f * depth, 0.0f, 1.0f));
                    frame.draw(e, *cylinder, world3 * segment(pts[a], pts[b], hs.edgeRadius),
                               material);
                }
            }
        }
        if (hs.showVertices) {
            sphere = sphere != nullptr ? sphere : assets.model("sphere");
            if (sphere != nullptr) {
                material.color = hs.vertexColor;
                const float d = 4.0f * hs.edgeRadius;
                for (Vec3 p : pts) {
                    frame.draw(e, *sphere, world3 * Mat4::trs(p, Quat{}, {d, d, d}), material);
                }
            }
        }
        if (hs.showFaces) {
            const std::uint64_t key = e.toBits();
            if (const Mesh* mesh = assets.dynamicMesh(key, faceMesh(poly, pts))) {
                keep.push_back(key);
                material.color = hs.faceColor;
                frame.draw(e, *mesh, world3, material);
            }
        }
    });
}

void drawCells(World& world, Renderer3D& renderer, RenderAssets3D& assets, HyperFrame& frame,
               const HyperSystem& hyper) {
    const ndim::HyperSpace* space = hyper.space();
    const HyperStructure* hs = world.get<HyperStructure>(hyper.structure());
    if (space == nullptr || hs == nullptr || !hs->showCells) {
        return;
    }
    const Model* cylinder = assets.model("cylinder");
    if (cylinder == nullptr) {
        return;
    }
    Material3D material;
    material.unlit = true;
    material.castShadows = false;
    material.color = hs->cellColor;
    auto outline = [&](const ndim::HyperCell& cell, const Mat4& transform) {
        for (const auto& [a, b] : cell.edges) {
            renderer.draw(*cylinder,
                          transform * segment(cell.vertices[a], cell.vertices[b], hs->edgeRadius),
                          material);
        }
    };
    if (frame.portals()) {
        for (std::size_t i = 0; i < frame.views().size(); ++i) {
            const ndim::PortalView& view = frame.views()[i];
            material.clipRegion = frame.regionOf(i);
            outline(space->cell(view.cell), view.transform);
        }
        return;
    }
    for (const ndim::CellPlacement& placement : hyper.placements()) {
        outline(space->cell(placement.cell), placement.transform);
    }
}

} // namespace

HyperFrame::HyperFrame(World& world, Renderer3D& renderer, const HyperSystem* hyper)
    : m_world(world), m_renderer(renderer), m_hyper(hyper) {
    const ndim::HyperSpace* space = hyper != nullptr ? hyper->space() : nullptr;
    const HyperStructure* hs =
        space != nullptr ? world.get<HyperStructure>(hyper->structure()) : nullptr;
    if (hs == nullptr || hs->rendering != "portals") {
        return;
    }
    // Which cell the eye is in: the view cell's frame is the world, so walk
    // from there to wherever the camera actually stands.
    const Vec3 eye = renderer.view().eye;
    const ndim::HyperLocation at = space->move(hyper->viewCell(), eye);
    ndim::PortalViewOptions options;
    options.maxDepth = std::max(hs->portalDepth, 0);
    options.maxViews = static_cast<std::size_t>(std::max(hs->maxPortalViews, 1));
    options.maxPlanes = Renderer3D::kMaxClipPlanes;
    const Frustum frustum = Frustum::fromMatrix(renderer.viewProjection());
    m_views = ndim::portalViews(*space, at.cell, inverse(at.jump), eye, frustum.planes, options);
    m_portals = true;
    m_viewsOfCell.assign(space->cellCount(), {});
    for (std::size_t i = 0; i < m_views.size(); ++i) {
        m_regions.push_back(m_views[i].clip.empty() ? 0 : renderer.addClipRegion(m_views[i].clip));
        m_viewsOfCell[m_views[i].cell].push_back(i);
    }
}

std::uint32_t HyperFrame::regionOf(std::size_t view) const {
    return view < m_regions.size() ? m_regions[view] : 0;
}

int HyperFrame::cellOf(Entity entity) {
    const auto found = m_cells.find(entity.toBits());
    if (found != m_cells.end()) {
        return found->second;
    }
    int cell = -1;
    for (Entity e = entity; e.valid(); e = m_world.parentOf(e)) {
        if (const HyperBody* hb = m_world.get<HyperBody>(e)) {
            cell = hb->cell;
            break;
        }
    }
    m_cells.emplace(entity.toBits(), cell);
    return cell;
}

template <typename DrawFn>
void HyperFrame::drawThroughViews(Entity entity, const Mat4& world, const Material3D& material,
                                  const DrawFn& drawAt) {
    const int cell = m_portals ? cellOf(entity) : -1;
    if (cell < 0 || static_cast<std::size_t>(cell) >= m_viewsOfCell.size()) {
        drawAt(world, material);
        return;
    }
    // From where the system put it back into its cell's frame, then out
    // through each view of that cell.
    const auto c = static_cast<std::uint32_t>(cell);
    const Mat4 local = inverse(m_hyper->cellToWorld(c)) * world;
    Material3D through = material;
    for (std::size_t v : m_viewsOfCell[c]) {
        through.clipRegion = m_regions[v];
        drawAt(m_views[v].transform * local, through);
    }
}

void HyperFrame::draw(Entity entity, const Model& model, const Mat4& world,
                      const Material3D& material, const ModelPose* pose) {
    drawThroughViews(entity, world, material, [&](const Mat4& m, const Material3D& mat) {
        m_renderer.draw(model, m, mat, pose);
    });
}

void HyperFrame::draw(Entity entity, const Mesh& mesh, const Mat4& world,
                      const Material3D& material) {
    drawThroughViews(entity, world, material,
                     [&](const Mat4& m, const Material3D& mat) { m_renderer.draw(mesh, m, mat); });
}

void drawHyperGeometry(World& world, Renderer3D& renderer, RenderAssets3D& assets, float alpha,
                       HyperFrame& frame) {
    std::vector<std::uint64_t> keep;
    drawShapes(world, frame, assets, alpha, keep);
    if (frame.hyper() != nullptr) {
        drawCells(world, renderer, assets, frame, *frame.hyper());
    }
    assets.keepDynamicMeshes(keep);
}

} // namespace splitter
