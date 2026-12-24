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
#include <set>

namespace splitter {

int AnimationStates::state(std::string_view name) const {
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

int AnimationGraph::layer(std::string_view name) const {
    for (std::size_t i = 0; i < layers.size(); ++i) {
        if (layers[i].name == name) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

std::vector<float> maskWeights(const AnimationMask& mask, const ModelRig& rig) {
    const bool onlyLeavesOut = std::all_of(mask.entries.begin(), mask.entries.end(),
                                           [](const auto& e) { return e.weight <= 0.0f; });
    std::vector<float> weights(rig.nodes.size());
    for (std::size_t i = 0; i < rig.nodes.size(); ++i) { // parents come first
        const ModelNode& node = rig.nodes[i];
        const auto entry = std::find_if(mask.entries.begin(), mask.entries.end(),
                                        [&](const auto& e) { return e.bone == node.name; });
        if (entry != mask.entries.end()) {
            weights[i] = std::clamp(entry->weight, 0.0f, 1.0f);
        } else if (node.parent >= 0) {
            weights[i] = weights[static_cast<std::size_t>(node.parent)];
        } else {
            weights[i] = onlyLeavesOut ? 1.0f : 0.0f;
        }
    }
    return weights;
}

// --- Parsing ------------------------------------------------------------------------------

namespace {

/// The built-in parameters, in the order updateStateMachines sets them.
constexpr std::string_view kBuiltIns[] = {kSpeedParameter, kVerticalSpeedParameter,
                                          kForwardSpeedParameter, kRightSpeedParameter,
                                          kTurnSpeedParameter};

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
        for (const std::string_view name : kBuiltIns) {
            g.parameters.push_back(
                {std::string(name), AnimationGraph::Parameter::Type::Float, 0.0f});
        }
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
        if (!parseStates(g, *root, g, false)) {
            return std::nullopt;
        }
        std::vector<std::pair<std::string, AnimationMask>> masks;
        if (const auto it = root->find("masks"); it != root->end()) {
            if (!it->is_object()) {
                return fail("'masks' must be an object of name: bones");
            }
            for (const auto& [name, value] : it->items()) {
                AnimationMask mask;
                if (!parseMask(value, "mask '" + name + "'", mask)) {
                    return std::nullopt;
                }
                masks.emplace_back(name, std::move(mask));
            }
        }
        if (const auto it = root->find("layers"); it != root->end()) {
            if (!it->is_object()) {
                return fail("'layers' must be an object of name: layer");
            }
            for (const auto& [name, value] : it->items()) {
                AnimationLayer layer;
                layer.name = name;
                if (!parseLayer(g, masks, value, layer)) {
                    return std::nullopt;
                }
                g.layers.push_back(std::move(layer));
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

    /// Reads "states", "start", and "transitions" of the graph or a layer.
    bool parseStates(const AnimationGraph& g, const json::Value& v, AnimationStates& out,
                     bool layer) {
        const auto states = v.find("states");
        if (states == v.end() || !states->is_object() || states->empty()) {
            fail("'states' must be an object with at least one state");
            return false;
        }
        for (const auto& [name, value] : states->items()) {
            out.states.push_back({});
            out.states.back().name = name;
        }
        std::size_t index = 0;
        for (const auto& [name, value] : states->items()) {
            if (!parseState(g, value, out.states[index++], layer)) {
                return false;
            }
        }
        if (const auto it = v.find("start"); it != v.end()) {
            out.start = it->is_string() ? out.state(it->get<std::string>()) : -1;
            if (out.start < 0) {
                fail("'start' must name a state");
                return false;
            }
        }
        if (const auto it = v.find("transitions"); it != v.end()) {
            if (!it->is_array()) {
                fail("'transitions' must be an array");
                return false;
            }
            for (const auto& t : *it) {
                if (!parseTransition(g, t, out)) {
                    return false;
                }
            }
        }
        return true;
    }

    /// A list of bones ("!name" leaves one out), or an object of bone: weight.
    bool parseMask(const json::Value& v, const std::string& what, AnimationMask& out) {
        if (v.is_array()) {
            for (const auto& bone : v) {
                std::string name = bone.is_string() ? bone.get<std::string>() : std::string();
                const bool leaveOut = !name.empty() && name[0] == '!';
                if (leaveOut) {
                    name.erase(0, 1);
                }
                if (name.empty()) {
                    fail(what + ": each bone is \"name\" or \"!name\"");
                    return false;
                }
                out.entries.push_back({std::move(name), leaveOut ? 0.0f : 1.0f});
            }
        } else if (v.is_object()) {
            for (const auto& [bone, weight] : v.items()) {
                if (!weight.is_number()) {
                    fail(what + ": the weight of '" + bone + "' must be a number from 0 to 1");
                    return false;
                }
                out.entries.push_back({bone, weight.get<float>()});
            }
        }
        if (out.entries.empty()) {
            fail(what + " must be a list of bones or an object of bone: weight");
            return false;
        }
        return true;
    }

    bool parseLayer(const AnimationGraph& g,
                    const std::vector<std::pair<std::string, AnimationMask>>& masks,
                    const json::Value& v, AnimationLayer& layer) {
        // Errors below come from code shared with the base states, so say where they are.
        const std::string where = "layer '" + layer.name + "': ";
        const auto located = [&](bool ok) {
            if (!ok && m_error != nullptr && !m_error->starts_with(where)) {
                *m_error = where + *m_error;
            }
            return ok;
        };
        if (layer.name.empty() || !v.is_object()) {
            fail("each layer needs a name and must be an object");
            return false;
        }
        if (!located(parseStates(g, v, layer, true))) {
            return false;
        }
        if (const auto it = v.find("mask"); it != v.end()) {
            if (it->is_string()) {
                const std::string name = it->get<std::string>();
                const auto found = std::find_if(masks.begin(), masks.end(),
                                                [&](const auto& m) { return m.first == name; });
                if (found == masks.end()) {
                    fail(where + "'mask' names unknown mask '" + name + "'");
                    return false;
                }
                layer.mask = found->second;
            } else if (!located(parseMask(*it, "'mask'", layer.mask))) {
                return false;
            }
        }
        if (const auto it = v.find("additive"); it != v.end()) {
            if (!it->is_boolean()) {
                fail(where + "'additive' must be true or false");
                return false;
            }
            layer.additive = it->get<bool>();
        }
        if (const auto it = v.find("relativeTo"); it != v.end()) {
            if (!it->is_string()) {
                fail(where + "'relativeTo' must be \"rest\", \"start\", or a clip name");
                return false;
            }
            layer.relativeTo = it->get<std::string>();
        }
        if (const auto it = v.find("weightBy"); it != v.end()) {
            if (!parameterRef(g, *it, where + "'weightBy'", layer.weightBy)) {
                return false;
            }
            // A switch fades by default; a number is taken to change smoothly already.
            layer.fade = g.parameters[static_cast<std::size_t>(layer.weightBy)].type ==
                                 AnimationGraph::Parameter::Type::Float
                             ? 0.0f
                             : 0.2f;
        }
        return located(number(v, "weight", layer.weight) && number(v, "fade", layer.fade));
    }

    /// Reads an optional number, leaving `out` alone if it is not there.
    bool number(const json::Value& v, const char* key, float& out) {
        const auto it = v.find(key);
        if (it == v.end()) {
            return true;
        }
        if (!it->is_number()) {
            fail(std::string("'") + key + "' must be a number");
            return false;
        }
        out = it->get<float>();
        return true;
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

    bool parseState(const AnimationGraph& g, const json::Value& v, AnimationGraph::State& s,
                    bool layer) {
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
            s.motions.push_back({it->get<std::string>(), {}, 1.0f});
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
                AnimationGraph::Motion motion;
                motion.clip = m["clip"].get<std::string>();
                if (!parseAt(m, where, motion.at) || !number(m, "speed", motion.speed)) {
                    return false;
                }
                s.motions.push_back(std::move(motion));
            }
        }
        if (s.motions.empty() && !layer) {
            fail(where + "needs a \"clip\" or \"clips\"");
            return false;
        }
        if (const auto it = v.find("blendBy"); it != v.end()) {
            const json::Value list = it->is_array() ? *it : json::Value::array({*it});
            for (const auto& p : list) {
                int index = -1;
                if (!parameterRef(g, p, where + "'blendBy'", index)) {
                    return false;
                }
                s.blendBy.push_back(index);
            }
        }
        if (s.blendBy.size() > 1) {
            for (const auto& m : s.motions) {
                if (m.at.size() != s.blendBy.size()) {
                    fail(where + "clip '" + m.clip + "' needs an \"at\" with one number for each " +
                         "parameter of 'blendBy'");
                    return false;
                }
            }
        } else {
            for (auto& m : s.motions) {
                if (m.at.size() > 1) {
                    fail(where + "clip '" + m.clip +
                         "' has more numbers in \"at\" than 'blendBy' " + "has parameters");
                    return false;
                }
                m.at.resize(1, 0.0f);
            }
            std::stable_sort(s.motions.begin(), s.motions.end(),
                             [](const auto& a, const auto& b) { return a.at[0] < b.at[0]; });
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

    /// Where a clip sits in its state's blend: a number, or a list of them.
    bool parseAt(const json::Value& motion, const std::string& where, std::vector<float>& out) {
        const auto it = motion.find("at");
        if (it == motion.end()) {
            return true;
        }
        const json::Value list = it->is_array() ? *it : json::Value::array({*it});
        for (const auto& x : list) {
            if (!x.is_number()) {
                fail(where + "\"at\" must be a number or a list of numbers");
                return false;
            }
            out.push_back(x.get<float>());
        }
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

    bool parseTransition(const AnimationGraph& g, const json::Value& v, AnimationStates& out) {
        if (!v.is_object()) {
            fail("each transition must be an object");
            return false;
        }
        AnimationGraph::Transition t;
        const std::string from = v.value("from", std::string("any"));
        t.from = from == "any" ? -1 : out.state(from);
        t.to = v.contains("to") && v["to"].is_string() ? out.state(v["to"].get<std::string>()) : -1;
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
        out.transitions.push_back(std::move(t));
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

/// One layer (or the base) of a running state machine.
struct LayerRun {
    StatePlay current;
    StatePlay from; ///< the state fading out
    float fade = 1.0f;
    float previousFade = 1.0f;
    float blend = 0.0f; ///< seconds the fade takes
    bool ended = false;
    /// A state to jump to at the next step, or -1.
    int requested = -1;
    /// How much of the layer shows, now and one step ago.
    float weight = 1.0f;
    float previousWeight = 1.0f;
    /// The layer's mask on the current rig; empty for every node.
    std::vector<float> mask;
};

/// Runtime bookkeeping beside each AnimationStateMachine. Not registered, never saved.
struct StateMachineRun {
    std::shared_ptr<const AnimationGraph> graph;
    std::vector<float> values;
    /// The base, then the graph's layers.
    std::vector<LayerRun> layers;
    /// The rig the masks are for.
    std::shared_ptr<const ModelRig> rig;
    /// How the entity moved in each of the latest steps, oldest first.
    struct Step {
        Vec3 moved;
        float turned = 0.0f; ///< radians, positive to the left
        float seconds = 0.0f;
    };
    std::vector<Step> steps;
    bool havePosition = false;
    Vec3 lastPosition;
    Quat lastRotation;
};

/// The states of the base (0) or a layer (1 and up).
const AnimationStates& statesOf(const AnimationGraph& g, std::size_t layer) {
    return layer == 0 ? static_cast<const AnimationStates&>(g) : g.layers[layer - 1];
}

/// Index into StateMachineRun::layers by name (empty: the base), or -1.
int layerIndex(const AnimationGraph& g, std::string_view name) {
    const int found = name.empty() ? 0 : g.layer(name);
    return name.empty() || found < 0 ? found : found + 1;
}

float fraction(float phase, bool loop) {
    if (!loop) {
        return std::clamp(phase, 0.0f, 1.0f);
    }
    return phase - std::floor(phase);
}

/// Each motion's share of a state at the parameters' current values.
void motionWeights(const AnimationGraph::State& s, const std::vector<float>& values,
                   std::vector<float>& weights) {
    const std::size_t count = s.motions.size();
    weights.assign(count, 0.0f);
    if (count == 0) {
        return;
    }
    if (count == 1 || s.blendBy.empty()) {
        weights[0] = 1.0f;
        return;
    }
    const auto value = [&](std::size_t axis) {
        return values[static_cast<std::size_t>(s.blendBy[axis])];
    };
    if (s.blendBy.size() == 1) {
        // Between the two nearest.
        const float x = value(0);
        const auto next = std::find_if(s.motions.begin(), s.motions.end(),
                                       [&](const auto& m) { return m.at[0] > x; });
        if (next == s.motions.begin()) {
            weights.front() = 1.0f;
        } else if (next == s.motions.end()) {
            weights.back() = 1.0f;
        } else {
            const auto i = static_cast<std::size_t>(next - s.motions.begin());
            const float a = s.motions[i - 1].at[0];
            const float t = (x - a) / (next->at[0] - a);
            weights[i - 1] = 1.0f - t;
            weights[i] = t;
        }
        return;
    }
    // Gradient bands: a clip's share falls from 1 at its own place to 0 at the place of each
    // other clip, along the line between the two, and the nearest of those falls counts. It
    // needs no triangulation, takes clips placed anywhere on any number of axes, is exactly
    // one clip at that clip's place, and never jumps as the parameters move. Beyond the
    // outermost clips on an axis, the value there holds.
    std::vector<float> point(s.blendBy.size());
    for (std::size_t axis = 0; axis < point.size(); ++axis) {
        const auto [low, high] = std::minmax_element(
            s.motions.begin(), s.motions.end(),
            [&](const auto& a, const auto& b) { return a.at[axis] < b.at[axis]; });
        point[axis] = std::clamp(value(axis), low->at[axis], high->at[axis]);
    }
    float total = 0.0f;
    for (std::size_t i = 0; i < count; ++i) {
        float share = 1.0f;
        for (std::size_t j = 0; j < count && share > 0.0f; ++j) {
            float along = 0.0f;
            float squared = 0.0f;
            for (std::size_t axis = 0; axis < s.blendBy.size(); ++axis) {
                const float to = s.motions[j].at[axis] - s.motions[i].at[axis];
                along += (point[axis] - s.motions[i].at[axis]) * to;
                squared += to * to;
            }
            if (squared > 0.0f) { // not itself, nor another clip at the same place
                share = std::min(share, std::max(0.0f, 1.0f - along / squared));
            }
        }
        weights[i] = share;
        total += share;
    }
    for (float& w : weights) {
        w = total > 0.0f ? w / total : 1.0f / static_cast<float>(count);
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

/// Adds a state at `phase` to a mix with a total weight of `weight`. `additive`
/// is the layer if it is one that adds, or nullptr.
void addState(const AnimationGraph::State& s, const ModelRig& rig, float phase, float weight,
              const std::vector<float>& values, const AnimationLayer* additive,
              detail::PoseMix& mix) {
    if (weight <= 0.0f) {
        return;
    }
    std::vector<float> weights;
    motionWeights(s, values, weights);
    float found = 0.0f; // clips the model lacks leave their share to the others
    for (std::size_t i = 0; i < s.motions.size(); ++i) {
        found += weights[i] > 0.0f && rig.clip(s.motions[i].clip) != nullptr ? weights[i] : 0.0f;
    }
    if (found <= 0.0f) {
        return;
    }
    ModelPose reference;
    const bool fromStart = additive != nullptr && additive->relativeTo == "start";
    if (additive != nullptr) {
        restPose(rig, reference);
        if (!fromStart && additive->relativeTo != "rest") {
            if (const AnimationClip* clip = rig.clip(additive->relativeTo)) {
                sampleClip(rig, *clip, 0.0f, 1.0f, reference);
            }
        }
    }
    const float f = fraction(phase, s.loop);
    for (std::size_t i = 0; i < s.motions.size(); ++i) {
        const AnimationClip* clip = rig.clip(s.motions[i].clip);
        if (clip == nullptr || weights[i] <= 0.0f) {
            continue;
        }
        if (fromStart) {
            sampleClip(rig, *clip, 0.0f, 1.0f, reference);
        }
        const float at = s.motions[i].speed < 0.0f ? 1.0f - f : f;
        mix.add(rig, *clip, at * clip->duration, weight * weights[i] / found,
                additive != nullptr ? &reference : nullptr);
    }
}

/// Lays one layer of a state machine over `pose`.
void applyLayer(const StateMachineRun& run, std::size_t index, const ModelRig& rig, float alpha,
                detail::PoseMix& mix, ModelPose& pose) {
    const LayerRun& layer = run.layers[index];
    const float strength = layer.previousWeight + (layer.weight - layer.previousWeight) * alpha;
    if (strength <= 0.0f) {
        return;
    }
    const AnimationStates& states = statesOf(*run.graph, index);
    const AnimationLayer* additive = index > 0 && run.graph->layers[index - 1].additive
                                         ? &run.graph->layers[index - 1]
                                         : nullptr;
    const float fade =
        layer.fade < 1.0f ? layer.previousFade + (layer.fade - layer.previousFade) * alpha : 1.0f;
    mix.reset(rig);
    const auto add = [&](const StatePlay& play, float weight) {
        if (play.state >= 0) {
            addState(states.states[static_cast<std::size_t>(play.state)], rig,
                     play.previousPhase + (play.phase - play.previousPhase) * alpha, weight,
                     run.values, additive, mix);
        }
    };
    add(layer.from, 1.0f - fade);
    add(layer.current, fade);
    mix.applyTo(rig, strength, layer.mask, additive != nullptr, pose);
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
        // New graph (or the file reloaded): keep the values of parameters and the states of
        // layers that kept their names.
        std::vector<float> values;
        std::vector<LayerRun> layers;
        if (graph) {
            for (const AnimationGraph::Parameter& p : graph->parameters) {
                const int old = run.graph ? run.graph->parameter(p.name) : -1;
                values.push_back(old >= 0 ? run.values[static_cast<std::size_t>(old)] : p.initial);
            }
            for (std::size_t i = 0; i <= graph->layers.size(); ++i) {
                const int old =
                    run.graph ? layerIndex(*run.graph, i > 0 ? graph->layers[i - 1].name : "") : -1;
                std::string state = i == 0 ? sm->state : std::string();
                if (old >= 0) {
                    const auto o = static_cast<std::size_t>(old);
                    const int s = run.layers[o].current.state;
                    state = statesOf(*run.graph, o).states[static_cast<std::size_t>(s)].name;
                }
                const AnimationStates& states = statesOf(*graph, i);
                const int found = states.state(state);
                LayerRun layer;
                layer.current.state = found >= 0 ? found : states.start;
                if (i > 0) {
                    layer.weight = layer.previousWeight = -1.0f; // not set yet
                }
                layers.push_back(std::move(layer));
            }
            sm->state = graph->states[static_cast<std::size_t>(layers.front().current.state)].name;
        }
        run.values = std::move(values);
        run.layers = std::move(layers);
        run.graph = std::move(graph);
        run.rig = nullptr;
    }
    return run.graph ? &run : nullptr;
}

/// Says once for each graph and name that the model lacks something the graph uses.
void warnMissing(const std::string& graph, const char* what, const std::string& name) {
    static std::set<std::string> warned;
    if (warned.insert(graph + "\n" + what + "\n" + name).second) {
        log::warn("{}: the model has no {} named '{}'", graph, what, name);
    }
}

/// Works out the layers' masks for a model, and checks the graph's names against it.
void fitToRig(StateMachineRun& run, const std::string& path, std::shared_ptr<const ModelRig> rig) {
    const AnimationGraph& g = *run.graph;
    for (std::size_t i = 0; i < run.layers.size(); ++i) {
        for (const AnimationGraph::State& s : statesOf(g, i).states) {
            for (const AnimationGraph::Motion& m : s.motions) {
                if (rig->clip(m.clip) == nullptr) {
                    warnMissing(path, "clip", m.clip);
                }
            }
        }
        if (i == 0) {
            continue;
        }
        const AnimationLayer& layer = g.layers[i - 1];
        if (layer.additive && layer.relativeTo != "rest" && layer.relativeTo != "start" &&
            rig->clip(layer.relativeTo) == nullptr) {
            warnMissing(path, "clip", layer.relativeTo);
        }
        for (const AnimationMask::Entry& entry : layer.mask.entries) {
            if (rig->node(entry.bone) < 0) {
                warnMissing(path, "bone", entry.bone);
            }
        }
        run.layers[i].mask =
            layer.mask.entries.empty() ? std::vector<float>{} : maskWeights(layer.mask, *rig);
    }
    run.rig = std::move(rig);
}

void beginState(LayerRun& layer, int to, float blend) {
    if (blend > 0.0f && layer.current.state >= 0) {
        layer.from = layer.current;
        layer.fade = 0.0f;
    } else {
        layer.from = {};
        layer.fade = 1.0f;
    }
    layer.blend = blend;
    layer.previousFade = layer.fade;
    layer.current = {to, 0.0f, 0.0f};
    layer.ended = false;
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

/// The cross-fade for jumping to a state: that of the first transition to it.
float jumpBlend(const AnimationStates& states, int to) {
    for (const AnimationGraph::Transition& t : states.transitions) {
        if (t.to == to) {
            return t.blend;
        }
    }
    return 0.2f;
}

/// Sets the built-in parameters (kBuiltIns) from how the entity moved lately.
void measureMovement(StateMachineRun& run, const Transform3D& t, float dt, float smoothing) {
    const Vec3 forward = rotate(t.rotation, kForward);
    if (run.havePosition) {
        const Vec3 before = rotate(run.lastRotation, kForward);
        // The signed angle between the two directions, seen from above.
        const float turn = std::atan2(before.z * forward.x - before.x * forward.z,
                                      before.x * forward.x + before.z * forward.z);
        run.steps.push_back({t.position - run.lastPosition, turn, dt});
        // Keep only as many steps as the smoothing time takes, and at least the latest.
        float seconds = 0.0f;
        std::size_t keep = 0;
        while (keep < run.steps.size() && (keep == 0 || seconds < smoothing - 1e-4f)) {
            ++keep;
            seconds += run.steps[run.steps.size() - keep].seconds;
        }
        run.steps.erase(run.steps.begin(), run.steps.end() - static_cast<std::ptrdiff_t>(keep));
        Vec3 moved;
        float turned = 0.0f;
        for (const StateMachineRun::Step& step : run.steps) {
            moved += step.moved;
            turned += step.turned;
        }
        const Vec3 v = moved / seconds;
        // Facing on the ground, whatever the pitch; straight up or down faces nowhere.
        const float level = std::sqrt(forward.x * forward.x + forward.z * forward.z);
        const float fx = level > 1e-4f ? forward.x / level : 0.0f;
        const float fz = level > 1e-4f ? forward.z / level : 0.0f;
        run.values[0] = std::sqrt(v.x * v.x + v.z * v.z);
        run.values[1] = v.y;
        run.values[2] = v.x * fx + v.z * fz;
        run.values[3] = v.z * fx - v.x * fz;
        run.values[4] = turned / seconds * 180.0f / kPi;
    }
    run.lastPosition = t.position;
    run.lastRotation = t.rotation;
    run.havePosition = true;
}

/// Moves a playing state on by its speed over its blended length.
void advance(StatePlay& play, const AnimationStates& states, const ModelRig& rig,
             const std::vector<float>& values, float scaledDt) {
    if (play.state < 0) {
        return;
    }
    const AnimationGraph::State& s = states.states[static_cast<std::size_t>(play.state)];
    std::vector<float> weights;
    motionWeights(s, values, weights);
    const float duration = stateDuration(s, rig, weights);
    float speed = s.speed;
    if (s.speedBy >= 0) {
        speed *= values[static_cast<std::size_t>(s.speedBy)];
    }
    if (duration > 0.0f) {
        play.phase += scaledDt * speed / duration;
    }
    if (!s.loop) {
        play.phase = std::clamp(play.phase, 0.0f, 1.0f);
    }
}

/// The first transition whose conditions hold, or nullptr (any-state ones included).
const AnimationGraph::Transition* pickTransition(const AnimationStates& states,
                                                 const StatePlay& play,
                                                 const std::vector<float>& values) {
    const bool loop = states.states[static_cast<std::size_t>(play.state)].loop;
    for (const AnimationGraph::Transition& t : states.transitions) {
        if ((t.from >= 0 && t.from != play.state) || (t.from < 0 && t.to == play.state)) {
            continue;
        }
        if (t.exitTime >= 0.0f) {
            // A loop is past the exit time once its cycle reaches it (or wraps, for 1).
            const bool reached = loop ? fraction(play.phase, true) >= t.exitTime ||
                                            std::floor(play.phase) > std::floor(play.previousPhase)
                                      : play.phase >= std::min(t.exitTime, 1.0f);
            if (!reached) {
                continue;
            }
        }
        if (std::all_of(t.conditions.begin(), t.conditions.end(), [&](const auto& c) {
                return passes(c, values[static_cast<std::size_t>(c.parameter)]);
            })) {
            return &t;
        }
    }
    return nullptr;
}

} // namespace

namespace detail {

void updateStateMachines(World& world, RenderAssets3D& assets, float dt,
                         std::vector<AnimationEvent>& events) {
    ModelPose pose;
    std::vector<int> usedTriggers;
    for (const Entity e : world.query<AnimationStateMachine, MeshRenderer>()) {
        const Model* model = modelOf(assets, *world.get<MeshRenderer>(e));
        StateMachineRun* run = model != nullptr ? runOf(world, assets, e) : nullptr;
        if (run == nullptr) {
            continue;
        }
        const ModelRig& rig = *model->rig;
        const AnimationGraph& g = *run->graph;
        AnimationStateMachine& sm = *world.get<AnimationStateMachine>(e);
        if (run->rig != model->rig) {
            fitToRig(*run, sm.graph, model->rig);
        }
        if (const auto* t = world.get<Transform3D>(e); t != nullptr && dt > 0.0f) {
            measureMovement(*run, *t, dt, sm.smoothing);
        }
        // A script or the editor named another state: go there.
        if (const int to = g.state(sm.state); to >= 0 && to != run->layers[0].current.state) {
            run->layers[0].requested = to;
        }

        // Every layer sees the same parameters, so one trigger can start something in several.
        usedTriggers.clear();
        for (std::size_t i = 0; i < run->layers.size(); ++i) {
            LayerRun& layer = run->layers[i];
            const AnimationStates& states = statesOf(g, i);
            const std::string layerName = i > 0 ? g.layers[i - 1].name : std::string();
            const auto stateName = [&](int s) {
                return states.states[static_cast<std::size_t>(s)].name;
            };
            const auto change = [&](int to, float blend) {
                const std::string previous = stateName(layer.current.state);
                beginState(layer, to, blend);
                events.push_back(
                    {e, AnimationEvent::Kind::StateChange, {}, stateName(to), previous, layerName});
            };
            if (layer.requested >= 0) {
                if (layer.requested != layer.current.state || i > 0) {
                    change(layer.requested, jumpBlend(states, layer.requested));
                }
                layer.requested = -1;
            }

            if (i > 0) {
                const AnimationLayer& l = g.layers[i - 1];
                const float by =
                    l.weightBy >= 0 ? run->values[static_cast<std::size_t>(l.weightBy)] : 1.0f;
                const float target = std::clamp(l.weight * by, 0.0f, 1.0f);
                const float step = l.fade > 0.0f ? dt / l.fade : 1.0f;
                const bool first = layer.weight < 0.0f;
                layer.previousWeight = first ? target : layer.weight;
                layer.weight =
                    first ? target : std::clamp(target, layer.weight - step, layer.weight + step);
            }
            layer.current.previousPhase = layer.current.phase;
            layer.from.previousPhase = layer.from.phase;
            layer.previousFade = layer.fade;
            advance(layer.current, states, rig, run->values, dt * sm.speed);
            if (layer.fade < 1.0f) {
                advance(layer.from, states, rig, run->values, dt * sm.speed);
                layer.fade =
                    layer.blend > 0.0f ? std::min(1.0f, layer.fade + dt / layer.blend) : 1.0f;
            }
            const AnimationGraph::State& cur =
                states.states[static_cast<std::size_t>(layer.current.state)];
            if (!cur.loop && layer.current.phase >= 1.0f && !layer.ended) {
                layer.ended = true;
                events.push_back({e,
                                  AnimationEvent::Kind::End,
                                  cur.motions.front().clip,
                                  cur.name,
                                  {},
                                  layerName});
            }
            if (const auto* t = pickTransition(states, layer.current, run->values)) {
                for (const AnimationGraph::Condition& c : t->conditions) {
                    if (g.parameters[static_cast<std::size_t>(c.parameter)].type ==
                        AnimationGraph::Parameter::Type::Trigger) {
                        usedTriggers.push_back(c.parameter);
                    }
                }
                change(t->to, t->blend);
            }
        }
        for (const int trigger : usedTriggers) {
            run->values[static_cast<std::size_t>(trigger)] = 0.0f;
        }
        sm.state = g.states[static_cast<std::size_t>(run->layers[0].current.state)].name;
        placeAttachments(world, e, rig, *world.get<MeshRenderer>(e), pose);
    }
}

void stateMachinePose(World& world, Entity entity, const ModelRig& rig, float alpha,
                      ModelPose& pose) {
    const StateMachineRun* run = world.get<StateMachineRun>(entity);
    if (run == nullptr || !run->graph) {
        return; // not started yet: at rest
    }
    static thread_local PoseMix mix;
    // Masks fit one model: right after a change of model only the base plays, for one step.
    const std::size_t count = run->rig.get() == &rig ? run->layers.size() : 1;
    for (std::size_t i = 0; i < count; ++i) {
        applyLayer(*run, i, rig, alpha, mix, pose);
    }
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

bool playAnimationState(World& world, RenderAssets3D& assets, Entity entity, std::string_view state,
                        std::string_view layer) {
    StateMachineRun* run = runOf(world, assets, entity);
    const int l = run != nullptr ? layerIndex(*run->graph, layer) : -1;
    const int s = l >= 0 ? statesOf(*run->graph, static_cast<std::size_t>(l)).state(state) : -1;
    if (s < 0) {
        return false;
    }
    if (l == 0) {
        world.get<AnimationStateMachine>(entity)->state = state;
    } else {
        run->layers[static_cast<std::size_t>(l)].requested = s;
    }
    return true;
}

std::optional<std::pair<std::string, float>> animationState(World& world, RenderAssets3D& assets,
                                                            Entity entity, std::string_view layer) {
    const StateMachineRun* run = runOf(world, assets, entity);
    const int l = run != nullptr ? layerIndex(*run->graph, layer) : -1;
    if (l < 0) {
        return std::nullopt;
    }
    const auto index = static_cast<std::size_t>(l);
    const StatePlay& play = run->layers[index].current;
    const AnimationGraph::State& s =
        statesOf(*run->graph, index).states[static_cast<std::size_t>(play.state)];
    return std::pair{s.name, fraction(play.phase, s.loop)};
}

std::optional<float> animationStateLength(World& world, RenderAssets3D& assets, Entity entity,
                                          std::string_view layer) {
    const StateMachineRun* run = runOf(world, assets, entity);
    const auto* mr = world.get<MeshRenderer>(entity);
    const Model* model = mr != nullptr ? detail::modelOf(assets, *mr) : nullptr;
    const int l = run != nullptr && model != nullptr ? layerIndex(*run->graph, layer) : -1;
    if (l < 0) {
        return std::nullopt;
    }
    const auto index = static_cast<std::size_t>(l);
    const AnimationGraph::State& s =
        statesOf(*run->graph, index)
            .states[static_cast<std::size_t>(run->layers[index].current.state)];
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
