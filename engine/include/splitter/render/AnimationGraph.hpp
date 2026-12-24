#pragma once
// Animation state machines: a graph file of states (one clip, or a blend of
// clips by one or more parameters), transitions with conditions on parameters,
// and layers that play more states on part of the body at the same time; and
// the AnimationStateMachine component that runs one on an entity's model.

#include "splitter/ecs/Entity.hpp"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace splitter {

class RenderAssets3D;
struct ModelRig;
class World;

/// States and the transitions between them. One is current at a time.
struct AnimationStates {
    /// One clip of a state, placed at `at` on the axes of the blend parameters.
    struct Motion {
        std::string clip;
        /// One value for each of State::blendBy.
        std::vector<float> at;
        /// Plays the clip faster (2) or slower (0.5) within the state; negative
        /// plays it backwards.
        float speed = 1.0f;
    };
    struct State {
        std::string name;
        /// Sorted by `at` if there is one blend parameter. With more than one
        /// motion, the state blends those around the parameters' values,
        /// keeping their cycles in step. Empty in a layer's state that lets
        /// the layers below show.
        std::vector<Motion> motions;
        /// Parameter indices, one for each axis of the blend space.
        std::vector<int> blendBy;
        float speed = 1.0f;
        int speedBy = -1; ///< parameter index that multiplies `speed`, or -1
        bool loop = true;
    };
    struct Condition {
        enum class Op { True, False, Greater, Less, GreaterEqual, LessEqual, Equal, NotEqual };
        int parameter = 0;
        Op op = Op::True;
        float value = 0.0f;
    };
    struct Transition {
        int from = -1; ///< state index, or -1 for any state
        int to = 0;
        std::vector<Condition> conditions;
        /// Seconds of cross-fade.
        float blend = 0.2f;
        /// Only when the state is at least this far through (0 to 1; through
        /// the current cycle for a loop). Negative: any time.
        float exitTime = -1.0f;
    };

    std::vector<State> states;
    std::vector<Transition> transitions;
    int start = 0;

    [[nodiscard]] int state(std::string_view name) const;
};

/// Which bones an animation layer moves, and how much. An entry counts for its
/// bone and every bone below it, up to one with an entry of its own.
struct AnimationMask {
    struct Entry {
        std::string bone; ///< the node's name in the model file
        float weight = 1.0f;
    };
    std::vector<Entry> entries;
};

/// The weight of each of the rig's nodes in a mask. Nodes under no entry get
/// 0, or 1 if every entry is 0 (a mask that only leaves bones out).
std::vector<float> maskWeights(const AnimationMask& mask, const ModelRig& rig);

/// More states, playing at the same time as the ones below: over them on the
/// bones the layer's clips move, or added on top.
struct AnimationLayer : AnimationStates {
    std::string name;
    /// The bones it may move. No entries: all of them.
    AnimationMask mask;
    /// Adds how its clips differ from a reference pose, rather than replacing
    /// what is below: a lean, a recoil, an aim up or down.
    bool additive = false;
    /// The reference: "rest" (the model at rest), "start" (each clip's own
    /// first frame), or the name of a clip, whose first frame it is.
    std::string relativeTo = "rest";
    /// How much of the layer shows (0 to 1), times `weightBy` if set.
    float weight = 1.0f;
    int weightBy = -1; ///< parameter index, or -1
    /// Seconds the weight takes to go from 0 to 1 when `weightBy` changes.
    float fade = 0.0f;
};

/// A parsed animation graph file (`*.anim.json`). Shared by every entity that
/// uses it; each keeps its own parameter values and current states.
///
///     {
///       "parameters": {"aiming": false, "fire": "trigger", "pitch": 0.0},
///       "start": "locomotion",
///       "states": {
///         "locomotion": {"blendBy": ["$rightSpeed", "$forwardSpeed"], "clips": [
///           {"clip": "idle", "at": [0, 0]}, {"clip": "walk", "at": [0, 1.7]},
///           {"clip": "strafe", "at": [1.7, 0]}, {"clip": "strafe", "at": [-1.7, 0], "speed":
///           -1}]},
///         "wave": {"clip": "wave", "loop": false}
///       },
///       "transitions": [
///         {"from": "locomotion", "to": "wave", "when": ["wave"]},
///         {"from": "wave", "to": "locomotion", "atEnd": true, "blend": 0.3}
///       ],
///       "masks": {"upper": ["spine", "!head"]},
///       "layers": {
///         "aim": {"mask": "upper", "weightBy": "aiming", "states": {"aim": {"clip": "aim"}}},
///         "recoil": {"additive": true, "relativeTo": "start", "states": {...}, ...}
///       }
///     }
///
/// The graph's own states are the base layer; `layers` go over it in order.
struct AnimationGraph : AnimationStates {
    struct Parameter {
        enum class Type { Float, Bool, Trigger };
        std::string name;
        Type type = Type::Float;
        float initial = 0.0f;
    };

    std::vector<Parameter> parameters;
    std::vector<AnimationLayer> layers;

    [[nodiscard]] int parameter(std::string_view name) const;
    [[nodiscard]] int layer(std::string_view name) const;
};

/// Built-in parameters every graph can read without declaring them, set from
/// the entity's movement each step: "$speed" (horizontal, meters per second),
/// "$verticalSpeed" (up is positive), "$forwardSpeed" and "$rightSpeed" (the
/// horizontal speed along the way the entity faces and to its right; negative
/// backwards and to the left), and "$turnSpeed" (degrees per second about the
/// vertical, positive to the left). AnimationStateMachine::smoothing evens them out.
inline constexpr std::string_view kSpeedParameter = "$speed";
inline constexpr std::string_view kVerticalSpeedParameter = "$verticalSpeed";
inline constexpr std::string_view kForwardSpeedParameter = "$forwardSpeed";
inline constexpr std::string_view kRightSpeedParameter = "$rightSpeed";
inline constexpr std::string_view kTurnSpeedParameter = "$turnSpeed";

/// Parses a graph file. On failure returns nullopt and sets `error`.
std::optional<AnimationGraph> parseAnimationGraph(std::string_view text,
                                                  std::string* error = nullptr);

/// Runs an animation graph on the entity's MeshRenderer model, in place of an
/// Animator. Scripts set parameters (anim.set, anim.trigger) and the graph
/// picks and blends clips.
struct AnimationStateMachine {
    /// The graph file ("anims/robot.anim.json").
    std::string graph;
    /// The current (base) state's name, kept up to date. Set it to jump to a state.
    std::string state;
    /// Multiplies every state's speed; 0 pauses.
    float speed = 1.0f;
    /// The built-in movement parameters are averages over this many seconds, so
    /// that a sudden turn or a position that arrives in bursts over the network
    /// does not make the animation jump. 0 uses the last step alone.
    float smoothing = 0.1f;
};

/// The graph the entity's AnimationStateMachine uses, or nullptr.
const AnimationGraph* animationGraphOf(World& world, RenderAssets3D& assets, Entity entity);
/// Sets a parameter (bools and triggers: nonzero is true). False if the entity
/// has no state machine or its graph has no such parameter.
bool setAnimationParameter(World& world, RenderAssets3D& assets, Entity entity,
                           std::string_view name, float value);
/// A parameter's value, or nullopt.
std::optional<float> animationParameter(World& world, RenderAssets3D& assets, Entity entity,
                                        std::string_view name);
/// Jumps a layer (empty: the base) to a state at the next step. False if there
/// is no such layer or state.
bool playAnimationState(World& world, RenderAssets3D& assets, Entity entity, std::string_view state,
                        std::string_view layer = {});
/// The current state's name and how far through it is (0 to 1; through the
/// current cycle for a loop), or nullopt. `layer` empty is the base.
std::optional<std::pair<std::string, float>>
animationState(World& world, RenderAssets3D& assets, Entity entity, std::string_view layer = {});
/// Seconds one cycle of the current state takes at its current blend and
/// speed (unscaled if its speed is 0), or nullopt. `layer` empty is the base.
std::optional<float> animationStateLength(World& world, RenderAssets3D& assets, Entity entity,
                                          std::string_view layer = {});

} // namespace splitter
