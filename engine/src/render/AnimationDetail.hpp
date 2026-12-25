#pragma once
// Internal pieces shared by Animator (Animation.cpp) and the animation state
// machine (AnimationGraph.cpp).

#include "splitter/render/Animation.hpp"

namespace splitter {

struct MeshRenderer;
struct Model;

namespace detail {

/// Averages clips by weight, keeping count for every node and property of how
/// much weight the clips that move it had. What no clip moves is thus left to
/// whatever is underneath: the rest pose, or a lower animation layer.
class PoseMix {
public:
    void reset(const ModelRig& rig);
    /// Adds a clip at `time`. With a `reference`, adds how it differs from that pose.
    void add(const ModelRig& rig, const AnimationClip& clip, float time, float weight,
             const ModelPose* reference = nullptr);
    /// Lays the average over `pose` by `strength` (0 to 1) times each node's
    /// `mask` (empty: every node fully); `additive` adds it on top instead.
    void applyTo(const ModelRig& rig, float strength, const std::vector<float>& mask, bool additive,
                 ModelPose& pose) const;

private:
    ModelPose m_pose;
    /// Total weight added to each node's translation, rotation, scale, and morph targets.
    std::vector<float> m_translation;
    std::vector<float> m_rotation;
    std::vector<float> m_scale;
    std::vector<float> m_morphs;
    std::vector<float> m_weights; ///< scratch
};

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
/// Poses an entity with an AnimationStateMachine over the rest pose in `pose`
/// (local transforms only).
void stateMachinePose(World& world, Entity entity, const ModelRig& rig, float alpha,
                      ModelPose& pose);

} // namespace detail
} // namespace splitter
