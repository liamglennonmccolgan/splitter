#pragma once
// Drawing in hyperspaces (private to render): HyperShapes, cell outlines, and
// portal views of every object in a cell.

#include "splitter/core/Math3D.hpp"
#include "splitter/ecs/Entity.hpp"
#include "splitter/ndim/PortalViews.hpp"

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace splitter {

class World;
class Renderer3D;
class RenderAssets3D;
class HyperSystem;
class Mesh;
struct Model;
struct Material3D;

/// One frame's views into the hyperspace. When the HyperStructure renders
/// with portals, an object in a cell is drawn once per view of that cell,
/// clipped to the view's window; otherwise it is drawn once, where it is.
class HyperFrame {
public:
    /// Works out the views from the renderer's current camera (call after
    /// Renderer3D::beginFrame). `hyper` may be null (no hyperspace).
    HyperFrame(World& world, Renderer3D& renderer, const HyperSystem* hyper);

    /// True when objects in cells are drawn through portals.
    [[nodiscard]] bool portals() const { return m_portals; }
    [[nodiscard]] const std::vector<ndim::PortalView>& views() const { return m_views; }
    /// The clip region id of view `view` (0 for the eye's own cell).
    [[nodiscard]] std::uint32_t regionOf(std::size_t view) const;
    [[nodiscard]] const HyperSystem* hyper() const { return m_hyper; }

    /// Draws a model for `entity` at `world` (its matrix in the world): through
    /// every view of its cell when the entity belongs to one and portals are
    /// on, otherwise once as given.
    void draw(Entity entity, const Model& model, const Mat4& world, const Material3D& material);
    void draw(Entity entity, const Mesh& mesh, const Mat4& world, const Material3D& material);

    /// The cell the entity (or the nearest ancestor with a HyperBody) is in, or -1.
    int cellOf(Entity entity);

private:
    template <typename Drawable>
    void drawThroughViews(Entity entity, const Drawable& item, const Mat4& world,
                          const Material3D& material);

    World& m_world;
    Renderer3D& m_renderer;
    const HyperSystem* m_hyper;
    bool m_portals = false;
    bool m_borderless = false; ///< wormholes in an ordinary 3D world
    std::vector<ndim::PortalView> m_views;
    std::vector<std::uint32_t> m_regions; ///< clip region id per view
    std::vector<bool> m_casts;            ///< whether a view's copies cast shadows
    std::vector<std::vector<std::size_t>> m_viewsOfCell;
    std::unordered_map<std::uint64_t, int> m_cells;
};

/// Submits every visible HyperShape, and the cells' outlines when the
/// HyperStructure asks for them. Called by renderWorld3D.
void drawHyperGeometry(World& world, Renderer3D& renderer, RenderAssets3D& assets, float alpha,
                       HyperFrame& frame);

} // namespace splitter
