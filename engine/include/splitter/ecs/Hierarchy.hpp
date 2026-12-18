#pragma once
// Parent/child transforms. The hierarchy itself (World::setParent,
// parentOf, childrenOf) lives on World; this is the transform side.

#include "splitter/ecs/Entity.hpp"
#include "splitter/ecs/Transform.hpp"

namespace splitter {

class World;

/// Brings every child's world transform up to date, parents before children.
/// A child that something moved since the last update keeps its new place
/// (its local transform is recomputed); every other child follows its
/// parent. Game runs this after scripts and after physics each fixed step,
/// so a game only calls it to read a child's position mid-step.
///
/// An entity with no transform passes its parent's transform through, so a
/// bare entity can group others without moving them.
void updateTransforms(World& world);
/// The same, for the descendants of one entity only.
void updateTransforms(World& world, Entity root);

/// The entity's world transform in 3D form (a Transform2D becomes a rotation
/// around Z); identity if it has neither transform nor a parent that has one.
[[nodiscard]] Transform3D worldTransform3D(const World& world, Entity entity);
/// The entity's world transform in 2D form (a Transform3D is flattened onto XY).
[[nodiscard]] Transform2D worldTransform2D(const World& world, Entity entity);

} // namespace splitter
