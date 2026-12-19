#pragma once
// Skeletal and node animation for glTF models: sampling clips into poses,
// and the Animator and BoneAttachment components that play them on entities.

#include "splitter/core/Math3D.hpp"
#include "splitter/ecs/Entity.hpp"
#include "splitter/render/Model.hpp"

#include <string>
#include <vector>

namespace splitter {

class ComponentRegistry;
class RenderAssets3D;
class World;

/// Most joints one skin may have (the size of the shaders' joint array).
inline constexpr std::size_t kMaxSkinJoints = 128;

/// One pose of a model: every node's local transform, and after
/// computeWorld(), its model-space matrix.
struct ModelPose {
    std::vector<Vec3> translation;
    std::vector<Quat> rotation;
    std::vector<Vec3> scale;
    std::vector<Mat4> world;
};

/// Sets every node to its rest transform.
void restPose(const ModelRig& rig, ModelPose& pose);
/// Samples `clip` at `time` seconds (clamped to the clip) and blends it over
/// the pose by `weight`: 1 replaces, 0.5 is halfway. Nodes the clip does not
/// animate are left as they are.
void sampleClip(const ModelRig& rig, const AnimationClip& clip, float time, float weight,
                ModelPose& pose);
/// Fills `pose.world` from the local transforms.
void computeWorld(const ModelRig& rig, ModelPose& pose);
/// The joint matrices of one skin (model space), as the shaders use them.
void skinMatrices(const ModelRig& rig, int skin, const ModelPose& pose, std::vector<Mat4>& out);

/// Plays animation clips of the entity's MeshRenderer model. Changing `clip`
/// cross-fades to the new one over `blend` seconds and restarts `time`.
/// Scripts change these fields directly, or call anim.play.
struct Animator {
    /// Name of the clip to play, as named in the model file. Empty: rest pose.
    std::string clip;
    /// 1 is normal speed; 0.5 half; negative plays backwards.
    float speed = 1.0f;
    /// Repeat the clip. A clip that does not loop holds its last frame and
    /// calls the script's `onAnimationEnd(clip)`.
    bool loop = true;
    /// False pauses the clip where it is.
    bool playing = true;
    /// Seconds into the clip. Set it to jump.
    float time = 0.0f;
    /// Seconds to cross-fade from the previous clip.
    float blend = 0.2f;
};

/// Keeps a child entity on one bone (node) of its parent's animated model: a
/// sword in a hand, a hat on a head. The entity must be a child of the entity
/// with the Animator; this sets its LocalTransform3D every step.
struct BoneAttachment {
    /// The node's name in the model file ("hand.R").
    std::string bone;
    /// Offset from the bone, in the bone's space.
    Vec3 position;
    Quat rotation;
};

/// Registers Animator, BoneAttachment, and AnimationStateMachine.
void registerAnimationComponents(ComponentRegistry& registry);

/// Something scripts hear about: a clip or state that reached its end without
/// looping (`onAnimationEnd`), or a state machine that changed state
/// (`onAnimationState`).
struct AnimationEvent {
    enum class Kind { End, StateChange };
    Entity entity;
    Kind kind = Kind::End;
    std::string clip;     ///< End: the clip (a state's first clip)
    std::string state;    ///< the state (state machines only)
    std::string previous; ///< StateChange: the state it left
};

/// Advances every Animator and AnimationStateMachine by `dt` seconds and
/// places BoneAttachment children. Returns what happened this step. Game
/// calls this each fixed step, after scripts.
std::vector<AnimationEvent> updateAnimators(World& world, RenderAssets3D& assets, float dt);

/// The pose to draw an animated entity with, between the last two steps
/// (`alpha` 0 to 1, as in rendering). False if it has no Animator or
/// AnimationStateMachine, or its model cannot be animated.
bool animatedPose(World& world, Entity entity, const ModelRig& rig, float alpha, ModelPose& pose);

} // namespace splitter
