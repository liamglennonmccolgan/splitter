#pragma once
// Animation state machines: a graph file of states (one clip, or a blend of
// clips by a parameter), transitions with conditions on parameters, and the
// AnimationStateMachine component that runs one on an entity's model.

#include "splitter/ecs/Entity.hpp"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace splitter {

class RenderAssets3D;
class World;

/// A parsed animation graph file (`*.anim.json`). Shared by every entity that
/// uses it; each keeps its own parameter values and current state.
///
///     {
///       "parameters": {"moving": false, "wave": "trigger", "speed": 0.0},
///       "start": "locomotion",
///       "states": {
///         "locomotion": {"blendBy": "$speed", "clips": [
///           {"clip": "idle", "at": 0}, {"clip": "walk", "at": 1.7}]},
///         "wave": {"clip": "wave", "loop": false}
///       },
///       "transitions": [
///         {"from": "locomotion", "to": "wave", "when": ["wave"]},
///         {"from": "wave", "to": "locomotion", "atEnd": true, "blend": 0.3}
///       ]
///     }
struct AnimationGraph {
    struct Parameter {
        enum class Type { Float, Bool, Trigger };
        std::string name;
        Type type = Type::Float;
        float initial = 0.0f;
    };
    /// One clip of a state, placed at `at` on the blend parameter's axis.
    struct Motion {
        std::string clip;
        float at = 0.0f;
        /// Plays the clip faster (2) or slower (0.5) within the state.
        float speed = 1.0f;
    };
    struct State {
        std::string name;
        /// Sorted by `at`. With more than one, the state blends the two
        /// nearest to the value of `blendBy`, keeping their cycles in step.
        std::vector<Motion> motions;
        int blendBy = -1; ///< parameter index, or -1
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

    std::vector<Parameter> parameters;
    std::vector<State> states;
    std::vector<Transition> transitions;
    int start = 0;

    [[nodiscard]] int state(std::string_view name) const;
    [[nodiscard]] int parameter(std::string_view name) const;
};

/// Built-in parameters every graph can read without declaring them, set from
/// the entity's movement each step: "$speed" (horizontal, meters per second)
/// and "$verticalSpeed" (up is positive).
inline constexpr std::string_view kSpeedParameter = "$speed";
inline constexpr std::string_view kVerticalSpeedParameter = "$verticalSpeed";

/// Parses a graph file. On failure returns nullopt and sets `error`.
std::optional<AnimationGraph> parseAnimationGraph(std::string_view text,
                                                  std::string* error = nullptr);

/// Runs an animation graph on the entity's MeshRenderer model, in place of an
/// Animator. Scripts set parameters (anim.set, anim.trigger) and the graph
/// picks and blends clips.
struct AnimationStateMachine {
    /// The graph file ("anims/robot.anim.json").
    std::string graph;
    /// The current state's name, kept up to date. Set it to jump to a state.
    std::string state;
    /// Multiplies every state's speed; 0 pauses.
    float speed = 1.0f;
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
/// The current state's name and how far through it is (0 to 1; through the
/// current cycle for a loop), or nullopt.
std::optional<std::pair<std::string, float>> animationState(World& world, RenderAssets3D& assets,
                                                            Entity entity);
/// Seconds one cycle of the current state takes at its current blend and
/// speed (unscaled if its speed is 0), or nullopt.
std::optional<float> animationStateLength(World& world, RenderAssets3D& assets, Entity entity);

} // namespace splitter
