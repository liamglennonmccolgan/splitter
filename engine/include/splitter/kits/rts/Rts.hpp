#pragma once

#include "splitter/core/Math.hpp"
#include "splitter/core/Math3D.hpp"
#include "splitter/ecs/Entity.hpp"

#include <functional>
#include <string>
#include <vector>

namespace splitter {

class ComponentRegistry;
class NavWorld;
class ScriptEngine;
class World;

/// Optional genre kit for real-time strategy: selecting units on screen
/// (click or drag a box) and ordering groups to move in formation. Nothing in
/// the core engine depends on it.
///
/// A unit is an entity with Transform3D, Selectable, and NavAgent (from the
/// nav module), usually with a MeshRenderer. The renderer draws identical
/// units in one instanced call, and agents steer around each other, so a few
/// hundred units run comfortably.
namespace rts {

/// Makes a unit pickable by the selection functions.
struct Selectable {
    /// Only units of the selecting team are picked ("player" by default).
    std::string team = "player";
    /// Pick radius around the unit's position, in meters, for clicks.
    float radius = 0.6f;
    /// Height of the unit's center above its position, where clicks and boxes aim.
    float height = 0.9f;
    /// Set by the selection functions; scripts may set it too.
    bool selected = false;
};

void registerComponents(ComponentRegistry& registry);

/// What the camera sees, for turning world points into pixels.
struct ScreenView {
    Mat4 viewProjection;
    Vec2 viewport;
};

/// Selects `team`'s units whose centers are inside `box` (pixels, any corner
/// order). Without `additive`, everything else of that team is deselected
/// first. A box smaller than a few pixels is treated as a click: the nearest
/// unit under the cursor is picked instead. Returns how many are now selected.
int selectInBox(World& world, const ScreenView& view, Rect box, const std::string& team,
                bool additive = false);

/// The unit of `team` under a pixel (nearest to the camera's view of it), or kNullEntity.
Entity pickAt(World& world, const ScreenView& view, Vec2 pixel, const std::string& team);

/// The selected units of `team`, in a stable order.
std::vector<Entity> selected(World& world, const std::string& team);

/// `count` places in a block around `center`, `spacing` meters apart, with
/// rows across `facing` (the direction the group will look). Front row first.
std::vector<Vec3> formationSlots(Vec3 center, Vec3 facing, int count, float spacing);

/// Sends `units` (with NavAgents) to `point` in formation, facing the way the
/// group travels. Units are matched to slots so their paths do not cross:
/// the ones in front take the front row, and left stays left. Slots are moved
/// onto the navmesh where they can be. Returns how many units were ordered.
int moveInFormation(World& world, NavWorld& nav, const std::vector<Entity>& units, Vec3 point,
                    float spacing = 1.2f);

/// Adds the `rts` script module to a game:
///   rts.select(x0, y0, x1, y1 [, additive [, team]]) -> count
///   rts.unitAt(x, y [, team]) -> entity or nil   (the unit under a pixel)
///   rts.selected([team]) -> {entities}
///   rts.move(point [, spacing [, team]]) -> count   (orders the selected units)
///   rts.stop([team])
/// `view` returns the current camera, and is called on each use.
void bindScripts(ScriptEngine& scripts, World& world, NavWorld& nav,
                 std::function<ScreenView()> view);

} // namespace rts
} // namespace splitter
