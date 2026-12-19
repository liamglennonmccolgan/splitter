#pragma once
// Internal pieces shared by Animator (Animation.cpp) and the animation state
// machine (AnimationGraph.cpp).

#include "splitter/render/Animation.hpp"

namespace splitter {

struct MeshRenderer;
struct Model;

namespace detail {

float wrapTime(float time, float duration);
/// Time between two steps of a clip, unwrapping a loop that passed its end.
float between(float previous, float now, float alpha, float duration, bool loop);
/// The MeshRenderer's model if it can be animated, else nullptr.
const Model* modelOf(RenderAssets3D& assets, const MeshRenderer& mr);
/// Poses the entity at its current step and places its BoneAttachment children.
void placeAttachments(World& world, Entity e, const ModelRig& rig, const MeshRenderer& mr,
                      ModelPose& pose);

/// Steps every AnimationStateMachine (called by updateAnimators).
void updateStateMachines(World& world, RenderAssets3D& assets, float dt,
                         std::vector<AnimationEvent>& events);
/// animatedPose for an entity with an AnimationStateMachine.
bool stateMachinePose(World& world, Entity entity, const ModelRig& rig, float alpha,
                      ModelPose& pose);

} // namespace detail
} // namespace splitter
