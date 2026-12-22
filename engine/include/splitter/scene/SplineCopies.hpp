#pragma once
// Rows of entities along a spline: fence posts, lamps, trees, coins. Each
// copy is an ordinary entity made from a prefab, so it can have scripts,
// physics, and children, and be changed, moved, or removed on its own.

#include "splitter/ecs/Transform.hpp"
#include "splitter/scene/Scene.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace splitter {

/// Keeps a row of prefab instances along a spline, as children of this entity.
/// They follow when the path changes, and appear or go when it gets longer or
/// shorter. Scene files hold only the copies that someone changed. Removing
/// this component leaves the copies where they are, as ordinary children.
struct SplineCopies {
    /// The spline to follow (see findSpline). Empty: this entity's own Spline,
    /// or its nearest parent's.
    std::string spline;
    /// Asset path of the prefab to place. Its own transform is kept, relative
    /// to the path.
    std::string prefab;
    /// Meters from one copy to the next, adjusted a little so they fit the
    /// path evenly. An open path gets one at each end.
    float spacing = 2.0f;
    /// Moves copies off the path. Along the path's axes: x to the right, y up,
    /// and -z ahead in 3D; x ahead and y to the left in 2D.
    Vec3 offset;
    /// Turns copies along the path: their forward (-Z) in 3D, their +X in 2D.
    bool orient = true;
    /// 3D: copies turn with the path but stand upright on slopes.
    bool upright = false;
    /// Copies left out, by index (from 1). Destroying a copy adds it here;
    /// taking it off the list brings the copy back.
    std::vector<float> removed;

    // Kept by syncSplineCopies; not saved.
    std::uint64_t version = 0;
    int count = 0;
    std::vector<int> made;
    std::string madeFrom;
    bool failed = false;
};

/// Marks an entity made by its parent's SplineCopies.
struct SplineCopy {
    /// Its place in the row, from 1 at the start of the path.
    int index = 0;
    /// Something else moved it (a person, a script, physics), so it stays
    /// where it is put instead of following the path. Set it back to false to
    /// return it to its place.
    bool moved = false;

    // Kept by syncSplineCopies; not saved.
    bool known = false;
    bool stayed = false; // `moved` as of the last sync
    Transform3D base;    // the prefab's own transform
    Transform3D placed;  // where it was last put, relative to the parent
};

/// Makes, places, and removes copies so every SplineCopies has the ones it
/// should. Loading a scene or prefab does this, and Game does it every step
/// (cheap when nothing changed). Call after updateTransforms.
void syncSplineCopies(World& world, const PrefabReader& prefabs);

/// Only takes note of what was done to the copies since the last sync (moved,
/// removed, duplicated). scene::save does this first.
void noteSplineCopyEdits(World& world);

} // namespace splitter
