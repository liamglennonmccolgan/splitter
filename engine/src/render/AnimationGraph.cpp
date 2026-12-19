#include "splitter/render/AnimationGraph.hpp"

#include "splitter/core/Log.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/render/Components3D.hpp"
#include "splitter/render/RenderSystem3D.hpp"

#include "render/AnimationDetail.hpp"
#include "json/Json.hpp"

#include <algorithm>
#include <cmath>

namespace splitter {

int AnimationGraph::state(std::string_view name) const {
    for (std::size_t i = 0; i < states.size(); ++i) {
        if (states[i].name == name) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int AnimationGraph::parameter(std::string_view name) const {
    for (std::size_t i = 0; i < parameters.size(); ++i) {
        if (parameters[i].name == name) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

// --- Parsing ------------------------------------------------------------------------------

namespace {

class GraphParser {
public:
    explicit GraphParser(std::string* error) : m_error(error) {}

    std::optional<AnimationGraph> parse(std::string_view text) {
        std::string parseError;
        const auto root = json::parse(text, &parseError);
        if (!root) {
            return fail(parseError);
        }
        if (!root->is_object()) {
            return fail("an animation graph is a JSON object");
        }
        AnimationGraph g;
        // Built-in parameters come first, so files can use them without declaring them.
        g.parameters.push_back(
            {std::string(kSpeedParameter), AnimationGraph::Parameter::Type::Float, 0.0f});
        g.parameters.push_back(
            {std::string(kVerticalSpeedParameter), AnimationGraph::Parameter::Type::Float, 0.0f});
        if (const auto it = root->find("parameters"); it != root->end()) {
            if (!it->is_object()) {
                return fail("'parameters' must be an object of name: initial value");
            }
            for (const auto& [name, value] : it->items()) {
                if (name.empty() || name[0] == '$' || g.parameter(name) >= 0) {
                    return fail("bad or repeated parameter name '" + name + "'");
                }
                AnimationGraph::Parameter p;
                p.name = name;
                if (value.is_boolean()) {
                    p.type = AnimationGraph::Parameter::Type::Bool;
                    p.initial = value.get<bool>() ? 1.0f : 0.0f;
                } else if (value.is_number()) {
                    p.initial = value.get<float>();
                } else if (value == "trigger") {
                    p.type = AnimationGraph::Parameter::Type::Trigger;
                } else {
                    return fail("parameter '" + name +
                                "' must be a number, true/false, or \"trigger\"");
                }
                g.parameters.push_back(std::move(p));
            }
        }
        const auto states = root->find("states");
        if (states == root->end() || !states->is_object() || states->empty()) {
            return fail("'states' must be an object with at least one state");
        }
        for (const auto& [name, value] : states->items()) {
            g.states.push_back({});
            g.states.back().name = name;
        }
        std::size_t index = 0;
        for (const auto& [name, value] : states->items()) {
            if (!parseState(g, value, g.states[index++])) {
                return std::nullopt;
            }
        }
        if (const auto it = root->find("start"); it != root->end()) {
            g.start = it->is_string() ? g.state(it->get<std::string>()) : -1;
            if (g.start < 0) {
                return fail("'start' must name a state");
            }
        }
        if (const auto it = root->find("transitions"); it != root->end()) {
            if (!it->is_array()) {
                return fail("'transitions' must be an array");
            }
            for (const auto& t : *it) {
                if (!parseTransition(g, t)) {
                    return std::nullopt;
                }
            }
        }
        return g;
    }

private:
    std::nullopt_t fail(const std::string& message) {
        if (m_error != nullptr) {
            *m_error = message;
        }
        return std::nullopt;
    }

    bool parameterRef(const AnimationGraph& g, const json::Value& v, const std::string& what,
                      int& out) {
        out = v.is_string() ? g.parameter(v.get<std::string>()) : -1;
        if (out < 0) {
            fail(what + " must name a parameter");
            return false;
        }
        return true;
    }

    bool parseState(const AnimationGraph& g, const json::Value& v, AnimationGraph::State& s) {
        const std::string where = "state '" + s.name + "': ";
        if (!v.is_object()) {
            fail(where + "must be an object");
            return false;
        }
        if (const auto it = v.find("clip"); it != v.end()) {
            if (!it->is_string()) {
                fail(where + "'clip' must be a clip name");
                return false;
            }
            s.motions.push_back({it->get<std::string>(), 0.0f, 1.0f});
        }
        if (const auto it = v.find("clips"); it != v.end()) {
            if (!it->is_array() || it->empty()) {
                fail(where + "'clips' must be a list of {clip, at, speed}");
                return false;
            }
            for (const auto& m : *it) {
                if (!m.is_object() || !m.contains("clip") || !m["clip"].is_string()) {
                    fail(where + "each of 'clips' needs a \"clip\" name");
                    return false;
                }
                s.motions.push_back(
                    {m["clip"].get<std::string>(), m.value("at", 0.0f), m.value("speed", 1.0f)});
            }
        }
        if (s.motions.empty()) {
            fail(where + "needs a \"clip\" or \"clips\"");
            return false;
        }
        std::stable_sort(s.motions.begin(), s.motions.end(),
                         [](const auto& a, const auto& b) { return a.at < b.at; });
        if (const auto it = v.find("blendBy"); it != v.end()) {
            if (!parameterRef(g, *it, where + "'blendBy'", s.blendBy)) {
                return false;
            }
        }
        if (const auto it = v.find("speedBy"); it != v.end()) {
            if (!parameterRef(g, *it, where + "'speedBy'", s.speedBy)) {
                return false;
            }
        }
        s.speed = v.value("speed", 1.0f);
        s.loop = v.value("loop", true);
        return true;
    }

    bool parseCondition(const AnimationGraph& g, const json::Value& v,
                        AnimationGraph::Condition& c) {
        using Op = AnimationGraph::Condition::Op;
        if (v.is_string()) {
            std::string name = v.get<std::string>();
            c.op = Op::True;
            if (!name.empty() && name[0] == '!') {
                c.op = Op::False;
                name.erase(0, 1);
            }
            c.parameter = g.parameter(name);
            if (c.parameter < 0) {
                fail("condition names unknown parameter '" + name + "'");
                return false;
            }
            return true;
        }
        if (!v.is_array() || v.size() != 3 || !v[1].is_string()) {
            fail("a condition is \"name\", \"!name\", or [\"name\", \">\", value]");
            return false;
        }
        if (!parameterRef(g, v[0], "a condition", c.parameter)) {
            return false;
        }
        static const std::pair<const char*, Op> ops[] = {
            {">", Op::Greater},    {"<", Op::Less},   {">=", Op::GreaterEqual},
            {"<=", Op::LessEqual}, {"==", Op::Equal}, {"!=", Op::NotEqual}};
        const std::string op = v[1].get<std::string>();
        const auto found = std::find_if(std::begin(ops), std::end(ops),
                                        [&](const auto& o) { return op == o.first; });
        if (found == std::end(ops)) {
            fail("unknown comparison '" + op + "'");
            return false;
        }
        c.op = found->second;
        if (v[2].is_boolean()) {
            c.value = v[2].get<bool>() ? 1.0f : 0.0f;
        } else if (v[2].is_number()) {
            c.value = v[2].get<float>();
        } else {
            fail("a condition compares with a number or true/false");
            return false;
        }
        return true;
    }

    bool parseTransition(AnimationGraph& g, const json::Value& v) {
        if (!v.is_object()) {
            fail("each transition must be an object");
            return false;
        }
        AnimationGraph::Transition t;
        const std::string from = v.value("from", std::string("any"));
        t.from = from == "any" ? -1 : g.state(from);
        t.to = v.contains("to") && v["to"].is_string() ? g.state(v["to"].get<std::string>()) : -1;
        if ((t.from < 0 && from != "any") || t.to < 0) {
            fail("transition from '" + from + "': 'from' and 'to' must name states");
            return false;
        }
        if (const auto it = v.find("when"); it != v.end()) {
            const json::Value list =
                it->is_array() && !(it->size() == 3 && (*it)[1].is_string() &&
                                    (*it)[0].is_string() && !(*it)[2].is_string())
                    ? *it
                    : json::Value::array({*it});
            for (const auto& c : list) {
                AnimationGraph::Condition condition;
                if (!parseCondition(g, c, condition)) {
                    return false;
                }
                t.conditions.push_back(condition);
            }
        }
        t.blend = std::max(0.0f, v.value("blend", 0.2f));
        t.exitTime = v.value("exitTime", -1.0f);
        if (v.value("atEnd", false)) {
            t.exitTime = 1.0f;
        }
        if (t.conditions.empty() && t.exitTime < 0.0f) {
            fail("transition from '" + from + "' needs \"when\", \"exitTime\", or \"atEnd\"");
            return false;
        }
        g.transitions.push_back(std::move(t));
        return true;
    }

    std::string* m_error;
};

} // namespace

std::optional<AnimationGraph> parseAnimationGraph(std::string_view text, std::string* error) {
    return GraphParser(error).parse(text);
}

// --- Running ------------------------------------------------------------------------------

namespace {

/// One state being played: where it is, as a fraction of its cycle. Loops keep
/// counting past 1, so drawing between steps never has to unwrap them.
struct StatePlay {
    int state = -1;
    float phase = 0.0f;
    float previousPhase = 0.0f;
};

/// Runtime bookkeeping beside each AnimationStateMachine. Not registered, never saved.
struct StateMachineRun {
    std::shared_ptr<const AnimationGraph> graph;
    std::string graphPath;
    std::vector<float> values;
    StatePlay current;
    StatePlay from; ///< the state fading out
    float fade = 1.0f;
    float previousFade = 1.0f;
    bool ended = false;
    bool havePosition = false;
    Vec3 lastPosition;
};

float fraction(float phase, bool loop) {
    if (!loop) {
        return std::clamp(phase, 0.0f, 1.0f);
    }
    return phase - std::floor(phase);
}

/// Each motion's share of a state at the parameters' current values.
void motionWeights(const AnimationGraph::State& s, const std::vector<float>& values,
                   std::vector<float>& weights) {
    weights.assign(s.motions.size(), 0.0f);
    if (s.motions.size() == 1 || s.blendBy < 0) {
        weights[0] = 1.0f;
        return;
    }
    const float x = values[static_cast<std::size_t>(s.blendBy)];
    if (x <= s.motions.front().at) {
        weights.front() = 1.0f;
        return;
    }
    if (x >= s.motions.back().at) {
        weights.back() = 1.0f;
        return;
    }
    for (std::size_t i = 0; i + 1 < s.motions.size(); ++i) {
        const float a = s.motions[i].at;
        const float b = s.motions[i + 1].at;
        if (x >= a && x < b) {
            const float t = b > a ? (x - a) / (b - a) : 0.0f;
            weights[i] = 1.0f - t;
            weights[i + 1] = t;
            return;
        }
    }
}

/// Seconds one cycle of the state takes at its current blend (before speed).
float stateDuration(const AnimationGraph::State& s, const ModelRig& rig,
                    const std::vector<float>& weights) {
    float duration = 0.0f;
    for (std::size_t i = 0; i < s.motions.size(); ++i) {
        if (const AnimationClip* clip = rig.clip(s.motions[i].clip); clip && weights[i] > 0.0f) {
            const float speed = s.motions[i].speed != 0.0f ? std::abs(s.motions[i].speed) : 1.0f;
            duration += weights[i] * clip->duration / speed;
        }
    }
    return duration;
}

/// Adds a state at `phase` into a pose being averaged: `total` is the weight
/// already in the pose, `weight` this state's share.
void accumulateState(const AnimationGraph& g, const ModelRig& rig, int state, float phase,
                     float weight, const std::vector<float>& values, float& total,
                     ModelPose& pose) {
    if (state < 0 || weight <= 0.0f) {
        return;
    }
    const AnimationGraph::State& s = g.states[static_cast<std::size_t>(state)];
    std::vector<float> weights;
    motionWeights(s, values, weights);
    const float f = fraction(phase, s.loop);
    for (std::size_t i = 0; i < s.motions.size(); ++i) {
        const AnimationClip* clip = rig.clip(s.motions[i].clip);
        const float w = weight * weights[i];
        if (clip == nullptr || w <= 0.0f) {
            continue;
        }
        total += w;
        // A running weighted average: each clip pulls the pose by its share of the total so far.
        sampleClip(rig, *clip, f * clip->duration, w / total, pose);
    }
}

StateMachineRun* runOf(World& world, RenderAssets3D& assets, Entity e) {
    auto* sm = world.get<AnimationStateMachine>(e);
    if (sm == nullptr) {
        return nullptr;
    }
    if (!world.has<StateMachineRun>(e)) {
        world.add<StateMachineRun>(e);
    }
    StateMachineRun& run = *world.get<StateMachineRun>(e);
    auto graph = assets.animationGraph(sm->graph);
    if (graph != run.graph) {
        // New graph (or the file reloaded): keep values of parameters that kept their names.
        std::vector<float> values;
        if (graph) {
            for (const AnimationGraph::Parameter& p : graph->parameters) {
                const int old = run.graph ? run.graph->parameter(p.name) : -1;
                values.push_back(old >= 0 ? run.values[static_cast<std::size_t>(old)] : p.initial);
            }
        }
        std::string state =
            run.graph && run.current.state >= 0
                ? run.graph->states[static_cast<std::size_t>(run.current.state)].name
                : sm->state;
        run.values = std::move(values);
        run.graph = std::move(graph);
        run.from = {};
        run.fade = run.previousFade = 1.0f;
        run.current = {};
        if (run.graph) {
            const int found = run.graph->state(state);
            run.current.state = found >= 0 ? found : run.graph->start;
            sm->state = run.graph->states[static_cast<std::size_t>(run.current.state)].name;
        }
    }
    return run.graph ? &run : nullptr;
}

void beginState(StateMachineRun& run, int to, float blend) {
    if (blend > 0.0f && run.current.state >= 0) {
        run.from = run.current;
        run.fade = 0.0f;
    } else {
        run.from = {};
        run.fade = 1.0f;
    }
    run.previousFade = run.fade;
    run.current = {to, 0.0f, 0.0f};
    run.ended = false;
}

bool passes(const AnimationGraph::Condition& c, float v) {
    using Op = AnimationGraph::Condition::Op;
    switch (c.op) {
    case Op::True:
        return v != 0.0f;
    case Op::False:
        return v == 0.0f;
    case Op::Greater:
        return v > c.value;
    case Op::Less:
        return v < c.value;
    case Op::GreaterEqual:
        return v >= c.value;
    case Op::LessEqual:
        return v <= c.value;
    case Op::Equal:
        return v == c.value;
    case Op::NotEqual:
        return v != c.value;
    }
    return false;
}

float transitionBlend(const AnimationGraph& g, int to) {
    for (const AnimationGraph::Transition& t : g.transitions) {
        if (t.to == to) {
            return t.blend;
        }
    }
    return 0.2f;
}

} // namespace

namespace detail {

void updateStateMachines(World& world, RenderAssets3D& assets, float dt,
                         std::vector<AnimationEvent>& events) {
    ModelPose pose;
    std::vector<float> weights;
    for (const Entity e : world.query<AnimationStateMachine, MeshRenderer>()) {
        const Model* model = modelOf(assets, *world.get<MeshRenderer>(e));
        StateMachineRun* run = model != nullptr ? runOf(world, assets, e) : nullptr;
        if (run == nullptr) {
            continue;
        }
        const ModelRig& rig = *model->rig;
        const AnimationGraph& g = *run->graph;
        AnimationStateMachine& sm = *world.get<AnimationStateMachine>(e);
        auto stateName = [&](int s) { return g.states[static_cast<std::size_t>(s)].name; };

        // Built-in movement parameters.
        if (const auto* t = world.get<Transform3D>(e); t != nullptr && dt > 0.0f) {
            if (run->havePosition) {
                const Vec3 d = t->position - run->lastPosition;
                run->values[0] = std::sqrt(d.x * d.x + d.z * d.z) / dt;
                run->values[1] = d.y / dt;
            }
            run->lastPosition = t->position;
            run->havePosition = true;
        }

        // A script or the editor named another state: go there.
        if (sm.state != stateName(run->current.state)) {
            const int to = g.state(sm.state);
            if (to >= 0) {
                const std::string previous = stateName(run->current.state);
                beginState(*run, to, transitionBlend(g, to));
                events.push_back({e, AnimationEvent::Kind::StateChange, {}, sm.state, previous});
            }
        }

        run->current.previousPhase = run->current.phase;
        run->from.previousPhase = run->from.phase;
        run->previousFade = run->fade;

        // Advance the playing states by their speed over their blended length.
        auto advance = [&](StatePlay& play) {
            if (play.state < 0) {
                return;
            }
            const AnimationGraph::State& s = g.states[static_cast<std::size_t>(play.state)];
            motionWeights(s, run->values, weights);
            const float duration = stateDuration(s, rig, weights);
            float speed = s.speed * sm.speed;
            if (s.speedBy >= 0) {
                speed *= run->values[static_cast<std::size_t>(s.speedBy)];
            }
            if (duration > 0.0f) {
                play.phase += dt * speed / duration;
            }
            if (!s.loop) {
                play.phase = std::clamp(play.phase, 0.0f, 1.0f);
            }
        };
        advance(run->current);
        if (run->fade < 1.0f) {
            advance(run->from);
            const float blend = transitionBlend(g, run->current.state);
            run->fade = blend > 0.0f ? std::min(1.0f, run->fade + dt / blend) : 1.0f;
        }
        const AnimationGraph::State& cur = g.states[static_cast<std::size_t>(run->current.state)];
        if (!cur.loop && run->current.phase >= 1.0f && !run->ended) {
            run->ended = true;
            events.push_back(
                {e, AnimationEvent::Kind::End, cur.motions.front().clip, cur.name, {}});
        }

        // The first transition whose conditions hold fires (any-state ones included).
        for (const AnimationGraph::Transition& t : g.transitions) {
            if ((t.from >= 0 && t.from != run->current.state) ||
                (t.from < 0 && t.to == run->current.state)) {
                continue;
            }
            if (t.exitTime >= 0.0f) {
                // A loop is past the exit time once its cycle reaches it (or wraps, for 1).
                const StatePlay& play = run->current;
                const bool reached =
                    cur.loop ? fraction(play.phase, true) >= t.exitTime ||
                                   std::floor(play.phase) > std::floor(play.previousPhase)
                             : play.phase >= std::min(t.exitTime, 1.0f);
                if (!reached) {
                    continue;
                }
            }
            const bool ok =
                std::all_of(t.conditions.begin(), t.conditions.end(), [&](const auto& c) {
                    return passes(c, run->values[static_cast<std::size_t>(c.parameter)]);
                });
            if (!ok) {
                continue;
            }
            for (const AnimationGraph::Condition& c : t.conditions) {
                if (g.parameters[static_cast<std::size_t>(c.parameter)].type ==
                    AnimationGraph::Parameter::Type::Trigger) {
                    run->values[static_cast<std::size_t>(c.parameter)] = 0.0f; // used up
                }
            }
            const std::string previous = cur.name;
            beginState(*run, t.to, t.blend);
            events.push_back({e, AnimationEvent::Kind::StateChange, {}, stateName(t.to), previous});
            break;
        }
        sm.state = stateName(run->current.state);
        placeAttachments(world, e, rig, *world.get<MeshRenderer>(e), pose);
    }
}

bool stateMachinePose(World& world, Entity entity, const ModelRig& rig, float alpha,
                      ModelPose& pose) {
    restPose(rig, pose);
    const StateMachineRun* run = world.get<StateMachineRun>(entity);
    if (run == nullptr || !run->graph || run->current.state < 0) {
        computeWorld(rig, pose);
        return true; // not started yet: at rest
    }
    const AnimationGraph& g = *run->graph;
    const float fade =
        run->fade < 1.0f ? run->previousFade + (run->fade - run->previousFade) * alpha : 1.0f;
    float total = 0.0f;
    if (fade < 1.0f) {
        accumulateState(g, rig, run->from.state,
                        run->from.previousPhase +
                            (run->from.phase - run->from.previousPhase) * alpha,
                        1.0f - fade, run->values, total, pose);
    }
    accumulateState(g, rig, run->current.state,
                    run->current.previousPhase +
                        (run->current.phase - run->current.previousPhase) * alpha,
                    fade, run->values, total, pose);
    computeWorld(rig, pose);
    return true;
}

} // namespace detail

// --- Queries for scripts ------------------------------------------------------------------

const AnimationGraph* animationGraphOf(World& world, RenderAssets3D& assets, Entity entity) {
    const StateMachineRun* run = runOf(world, assets, entity);
    return run != nullptr ? run->graph.get() : nullptr;
}

bool setAnimationParameter(World& world, RenderAssets3D& assets, Entity entity,
                           std::string_view name, float value) {
    StateMachineRun* run = runOf(world, assets, entity);
    const int p =
        run != nullptr && !name.empty() && name[0] != '$' ? run->graph->parameter(name) : -1;
    if (p < 0) {
        return false;
    }
    if (run->graph->parameters[static_cast<std::size_t>(p)].type !=
        AnimationGraph::Parameter::Type::Float) {
        value = value != 0.0f ? 1.0f : 0.0f;
    }
    run->values[static_cast<std::size_t>(p)] = value;
    return true;
}

std::optional<float> animationParameter(World& world, RenderAssets3D& assets, Entity entity,
                                        std::string_view name) {
    const StateMachineRun* run = runOf(world, assets, entity);
    const int p = run != nullptr ? run->graph->parameter(name) : -1;
    if (p < 0) {
        return std::nullopt;
    }
    return run->values[static_cast<std::size_t>(p)];
}

std::optional<std::pair<std::string, float>> animationState(World& world, RenderAssets3D& assets,
                                                            Entity entity) {
    const StateMachineRun* run = runOf(world, assets, entity);
    if (run == nullptr || run->current.state < 0) {
        return std::nullopt;
    }
    const AnimationGraph::State& s =
        run->graph->states[static_cast<std::size_t>(run->current.state)];
    return std::pair{s.name, fraction(run->current.phase, s.loop)};
}

std::optional<float> animationStateLength(World& world, RenderAssets3D& assets, Entity entity) {
    const StateMachineRun* run = runOf(world, assets, entity);
    const auto* mr = world.get<MeshRenderer>(entity);
    const Model* model = mr != nullptr ? detail::modelOf(assets, *mr) : nullptr;
    if (run == nullptr || model == nullptr || run->current.state < 0) {
        return std::nullopt;
    }
    const AnimationGraph::State& s =
        run->graph->states[static_cast<std::size_t>(run->current.state)];
    std::vector<float> weights;
    motionWeights(s, run->values, weights);
    float speed = s.speed * world.get<AnimationStateMachine>(entity)->speed;
    if (s.speedBy >= 0) {
        speed *= run->values[static_cast<std::size_t>(s.speedBy)];
    }
    const float duration = stateDuration(s, *model->rig, weights);
    return speed != 0.0f ? duration / std::abs(speed) : duration;
}

} // namespace splitter
