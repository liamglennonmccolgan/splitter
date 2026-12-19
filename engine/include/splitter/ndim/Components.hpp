#pragma once
// Components for N-dimensional shapes and hyperspaces. All are registered,
// so they work in scene files, Lua, and the editor.

#include "splitter/core/Math3D.hpp"

#include <string>
#include <vector>

namespace splitter {

class ComponentRegistry;

/// Draws an N-dimensional shape at the entity's Transform3D, projected or
/// sliced down to 3D, and turns it in any of its rotation planes.
struct HyperShape {
    /// A shape name (see ndim::shapes::byName): "tesseract", "24-cell",
    /// "cube:5", "duoprism:3,7", "prism:dodecahedron", "triangle * square", ...
    std::string shape = "tesseract";
    /// Circumradius in meters (before the entity's scale).
    float size = 1.0f;
    /// Orientation as one angle per rotation plane, in the order xy, xz, xw,
    /// yz, yw, zw for 4D (pairs of axes a < b in order; ndim::planeAxes).
    /// Missing entries are 0. Degrees in data files.
    std::vector<float> angles;
    /// Turning speed per rotation plane, same order. Degrees per second in
    /// data files. The engine adds it to `angles` every fixed step.
    std::vector<float> spin;
    /// Where the N-dimensional shape sits before projection, in its own
    /// axes and in meters (x, y, z, w, ...). Moving it along w carries it
    /// into or out of a slice.
    std::vector<float> offset;
    /// "perspective" (a 4D eye looks along -w, so the near cell looks big),
    /// "orthographic" (drop the extra axes), or "slice" (the 3D cross-section
    /// at w = `slice`, what a 3D being would see of it).
    std::string projection = "perspective";
    /// Perspective: how far the eye is along the last axis, in circumradii.
    float viewDistance = 3.0f;
    /// Slice: where the cutting hyperplane crosses the last axis, in meters.
    float slice = 0.0f;
    bool showEdges = true;
    bool showVertices = false;
    bool showFaces = false;
    /// Edge thickness in meters (vertex spheres are twice as wide).
    float edgeRadius = 0.02f;
    Color edgeColor{0.95f, 0.75f, 0.35f, 1.0f};
    /// Edges blend toward this color with depth in the dropped axis, so the
    /// far side of a 4D shape reads as far. Set it to edgeColor to turn off.
    Color farEdgeColor{0.3f, 0.5f, 1.0f, 1.0f};
    Color vertexColor{1.0f, 1.0f, 1.0f, 1.0f};
    /// Alpha below 1 makes faces see-through (both sides are drawn).
    Color faceColor{0.4f, 0.7f, 1.0f, 0.25f};
    bool unlit = true;
    bool visible = true;
};

/// Turns the entity into a hyperspace: the boundary of a 3D or 4D polytope
/// as a playable world of cells (see ndim::HyperSpace). One per scene; the
/// first is used. HyperBody entities live in it.
struct HyperStructure {
    /// A rank 3 or 4 shape name: "tesseract", "24-cell", "120-cell", "cube",
    /// "duoprism:4,6", ...
    std::string shape = "tesseract";
    /// Length of the shortest edge in meters: the size of each cell.
    float edgeLength = 10.0f;
    /// Name of the HyperBody (usually the player) whose cell is the center
    /// of the world. When it walks into another cell, everything is
    /// re-centered on that cell. Empty keeps `viewCell` fixed.
    std::string observer;
    /// The cell drawn at the origin. Follows the observer.
    int viewCell = 0;
    /// How many faces away from the view cell other cells are laid out, and
    /// so simulated (and, when `rendering` is "unfolded", drawn) where they
    /// appear. Cells beyond are parked far away, out of sight; their bodies
    /// still interact within each cell.
    int viewDepth = 2;
    /// "portals": each face of the camera's cell is a window onto the cell
    /// behind it, recursively, so the curved space is seen without gaps (see
    /// ndim::portalViews). "unfolded": cells are drawn where they are laid
    /// out, which leaves gaps where space curves but costs one draw per object.
    std::string rendering = "portals";
    /// Portals: the most faces a line of sight passes through.
    int portalDepth = 6;
    /// Portals: the most views of cells drawn per frame (each draws that
    /// cell's objects once more); nearer views first, then the biggest.
    int maxPortalViews = 64;
    /// Draw the cells' edges.
    bool showCells = true;
    Color cellColor{0.6f, 0.85f, 1.0f, 0.6f};
    float edgeRadius = 0.03f;
};

/// Places the entity in the hyperspace: which cell it is in and where in that
/// cell's own frame. The engine keeps Transform3D (where it appears from the
/// view cell) in step both ways, like LocalTransform3D under a parent: move
/// the Transform3D (physics, a controller, a script, the editor) and this
/// follows, crossing into the next cell through any face it passes; edit
/// this and the Transform3D follows. Put it on root entities only; children
/// come along through the hierarchy.
struct HyperBody {
    int cell = 0;
    /// Position in the cell's frame (origin at the cell's center).
    Vec3 position;
    Quat rotation;
    /// False keeps the body in its cell: it may leave the cell's shape, but
    /// never changes cell.
    bool crossesCells = true;
};

/// One mouth of a wormhole: a window glued to another mouth anywhere in the
/// hyperspace, in another cell or elsewhere in the same one, through the 4D
/// space around the cells (see ndim/Wormhole.hpp). Put it on an entity with a
/// HyperBody; the body's place is the mouth's center, and the window lies in
/// its local xy plane, its front facing local +z (both sides are open).
/// In a scene without a HyperStructure, put it on a plain Transform3D: the
/// one 3D world folds along an unseen fourth axis so the two windows touch,
/// and with showRim off nothing shows where.
/// Bodies that pass through the window come out of the other mouth, and
/// with portal rendering each mouth shows what lies past the other.
struct Wormhole {
    /// Name of the entity with the other mouth. Naming it from one side is
    /// enough; a pair takes its size from the first of the two in the scene
    /// that names the other.
    std::string target;
    /// The window, in meters.
    float width = 2.0f;
    float height = 3.0f;
    /// 4 is a rectangle; 3 to 8 give a polygon of that many sides.
    int sides = 4;
    /// Outline the window, so the mouth can be found.
    bool showRim = true;
    Color rimColor{0.65f, 0.4f, 1.0f, 1.0f};
    float rimRadius = 0.06f;
};

/// Registers HyperShape, HyperStructure, HyperBody, and Wormhole.
void registerNdimComponents(ComponentRegistry& registry);

} // namespace splitter
