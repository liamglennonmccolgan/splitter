#include <splitter/render/AnimationGraph.hpp>
#include <splitter/render/Model.hpp>

#include <doctest/doctest.h>

#include <string>

using namespace splitter;

namespace {

constexpr const char* kGraph = R"({
  // Comments are allowed.
  "parameters": {"speed": 0.0, "grounded": true, "jump": "trigger"},
  "start": "move",
  "states": {
    "fall": {"clip": "fall"},
    "move": {"blendBy": "speed", "speedBy": "speed", "clips": [
      {"clip": "run", "at": 4.0, "speed": 1.5}, {"clip": "idle", "at": 0.0}, {"clip": "walk", "at": 1.5}]},
    "jump": {"clip": "jump", "loop": false, "speed": 2}
  },
  "transitions": [
    {"from": "move", "to": "jump", "when": "jump", "blend": 0.1},
    {"to": "fall", "when": ["!grounded", ["$verticalSpeed", "<", -1]]},
    {"from": "fall", "to": "move", "when": ["grounded"]},
    {"from": "jump", "to": "move", "atEnd": true},
    {"from": "move", "to": "move", "when": ["speed", ">=", 10], "exitTime": 0.5}
  ]
})";

std::string errorOf(const std::string& text) {
    std::string error;
    CHECK_FALSE(parseAnimationGraph(text, &error).has_value());
    return error;
}

} // namespace

TEST_CASE("animation graphs parse parameters, blend states, and transitions") {
    std::string error;
    const auto g = parseAnimationGraph(kGraph, &error);
    REQUIRE_MESSAGE(g.has_value(), error);
    // Built-ins first, then the file's parameters in order.
    REQUIRE(g->parameters.size() == 8);
    CHECK(g->parameter("$speed") == 0);
    CHECK(g->parameter("$verticalSpeed") == 1);
    CHECK(g->parameters[6].type == AnimationGraph::Parameter::Type::Bool);
    CHECK(g->parameters[6].initial == 1.0f);
    CHECK(g->parameters[7].type == AnimationGraph::Parameter::Type::Trigger);
    CHECK(g->parameter("nope") == -1);

    REQUIRE(g->states.size() == 3);
    CHECK(g->start == g->state("move"));
    const auto& move = g->states[static_cast<std::size_t>(g->state("move"))];
    REQUIRE(move.motions.size() == 3);
    CHECK(move.motions[0].clip == "idle"); // sorted by "at"
    CHECK(move.motions[2].clip == "run");
    CHECK(move.motions[2].speed == 1.5f);
    CHECK(move.blendBy == std::vector<int>{g->parameter("speed")});
    CHECK(move.speedBy == g->parameter("speed"));
    const auto& jump = g->states[static_cast<std::size_t>(g->state("jump"))];
    CHECK_FALSE(jump.loop);
    CHECK(jump.speed == 2.0f);

    REQUIRE(g->transitions.size() == 5);
    using Op = AnimationGraph::Condition::Op;
    CHECK(g->transitions[0].conditions.size() == 1); // a bare string is one condition
    CHECK(g->transitions[0].conditions[0].op == Op::True);
    CHECK(g->transitions[0].blend == doctest::Approx(0.1f));
    CHECK(g->transitions[1].from == -1); // no "from": any state
    REQUIRE(g->transitions[1].conditions.size() == 2);
    CHECK(g->transitions[1].conditions[0].op == Op::False);
    CHECK(g->transitions[1].conditions[1].op == Op::Less);
    CHECK(g->transitions[1].conditions[1].value == -1.0f);
    CHECK(g->transitions[3].exitTime == 1.0f);
    CHECK(g->transitions[4].conditions[0].op == Op::GreaterEqual);
    CHECK(g->transitions[4].exitTime == doctest::Approx(0.5f));
}

TEST_CASE("animation graph errors say what is wrong") {
    CHECK(errorOf("[1]").find("object") != std::string::npos);
    CHECK(errorOf(R"({"states": {}})").find("states") != std::string::npos);
    CHECK(errorOf(R"({"states": {"a": {}}})").find("clip") != std::string::npos);
    CHECK(errorOf(R"({"states": {"a": {"clip": "x", "blendBy": "speed"}}})").find("parameter") !=
          std::string::npos);
    CHECK(errorOf(R"({"states": {"a": {"clip": "x"}}, "start": "b"})").find("start") !=
          std::string::npos);
    CHECK(
        errorOf(R"({"states": {"a": {"clip": "x"}}, "transitions": [{"to": "b", "atEnd": true}]})")
            .find("name states") != std::string::npos);
    CHECK(
        errorOf(R"({"states": {"a": {"clip": "x"}}, "transitions": [{"to": "a"}]})").find("when") !=
        std::string::npos);
    CHECK(errorOf(R"({"parameters": {"s": 0}, "states": {"a": {"clip": "x"}},
                      "transitions": [{"to": "a", "when": ["s", "~", 1]}]})")
              .find("comparison") != std::string::npos);
    CHECK(errorOf(R"({"parameters": {"$mine": 0}, "states": {"a": {"clip": "x"}}})")
              .find("parameter") != std::string::npos);
    CHECK(errorOf(R"({"parameters": {"p": "maybe"}, "states": {"a": {"clip": "x"}}})")
              .find("trigger") != std::string::npos);
}

TEST_CASE("animation graphs parse blend spaces, masks, and layers") {
    std::string error;
    const auto g = parseAnimationGraph(R"({
      "parameters": {"aiming": false, "pitch": 0.0},
      "states": {"move": {"blendBy": ["$rightSpeed", "$forwardSpeed"], "clips": [
        {"clip": "idle", "at": [0, 0]}, {"clip": "walk", "at": [0, -2], "speed": -1}]}},
      "masks": {"upper": ["spine", "!head"]},
      "layers": {
        "aim": {"mask": "upper", "weightBy": "aiming", "states": {"aim": {"clip": "aim"}}},
        "lean": {
          "mask": {"spine": 0.5}, "additive": true, "relativeTo": "aim", "weightBy": "pitch",
          "weight": 0.8, "start": "on", "states": {"off": {}, "on": {"clip": "lean"}},
          "transitions": [{"from": "off", "to": "on", "when": "aiming"}]
        }
      }
    })",
                                       &error);
    REQUIRE_MESSAGE(g.has_value(), error);
    const auto& move = g->states[0];
    CHECK(move.blendBy ==
          std::vector<int>{g->parameter("$rightSpeed"), g->parameter("$forwardSpeed")});
    CHECK(move.motions[1].at == std::vector<float>{0.0f, -2.0f});
    CHECK(move.motions[1].speed == -1.0f);

    REQUIRE(g->layers.size() == 2); // in the file's order
    const AnimationLayer& aim = g->layers[0];
    CHECK(aim.name == "aim");
    CHECK_FALSE(aim.additive);
    CHECK(aim.weightBy == g->parameter("aiming"));
    CHECK(aim.fade == doctest::Approx(0.2f)); // switches fade unless told otherwise
    REQUIRE(aim.mask.entries.size() == 2);
    CHECK(aim.mask.entries[1].bone == "head");
    CHECK(aim.mask.entries[1].weight == 0.0f);
    const AnimationLayer& lean = g->layers[1];
    CHECK(g->layer("lean") == 1);
    CHECK(lean.additive);
    CHECK(lean.relativeTo == "aim");
    CHECK(lean.weight == doctest::Approx(0.8f));
    CHECK(lean.fade == 0.0f);
    CHECK(lean.start == 1);
    CHECK(lean.states[0].motions.empty());
    CHECK(lean.transitions.size() == 1);
}

TEST_CASE("animation layer errors say which layer is wrong") {
    const auto layer = [](const std::string& body) {
        return errorOf(
            R"({"parameters": {"x": 0}, "states": {"a": {"clip": "x"}}, "layers": {"top": )" +
            body + "}}");
    };
    CHECK(layer("{}").find("layer 'top': 'states'") != std::string::npos);
    CHECK(layer(R"({"mask": "legs", "states": {"a": {}}})").find("unknown mask 'legs'") !=
          std::string::npos);
    CHECK(layer(R"({"mask": [], "states": {"a": {}}})").find("list of bones") != std::string::npos);
    CHECK(layer(R"({"weightBy": "y", "states": {"a": {}}})").find("parameter") !=
          std::string::npos);
    CHECK(layer(R"({"weight": "big", "states": {"a": {}}})").find("number") != std::string::npos);
    CHECK(errorOf(R"({"parameters": {"x": 0, "y": 0}, "states": {"a": {"blendBy": ["x", "y"],
                      "clips": [{"clip": "c", "at": 1}]}}})")
              .find("one number for each") != std::string::npos);
    CHECK(errorOf(R"({"states": {"a": {"clips": [{"clip": "c", "at": [1, 2]}]}}})")
              .find("more numbers") != std::string::npos);
}

TEST_CASE("masks cover the bones below their entries") {
    ModelRig rig;
    const auto add = [&](const char* name, int parent) {
        ModelNode node;
        node.name = name;
        node.parent = parent;
        rig.nodes.push_back(node);
    };
    add("hips", -1);
    add("spine", 0);
    add("head", 1);
    add("arm", 1);
    add("hand", 3);
    add("leg", 0);
    using Weights = std::vector<float>;
    CHECK(maskWeights({{{"spine", 1.0f}}}, rig) == Weights{0, 1, 1, 1, 1, 0});
    CHECK(maskWeights({{{"spine", 1.0f}, {"head", 0.0f}}}, rig) == Weights{0, 1, 0, 1, 1, 0});
    CHECK(maskWeights({{{"spine", 0.5f}, {"arm", 1.0f}}}, rig) == Weights{0, 0.5f, 0.5f, 1, 1, 0});
    // Nothing but bones to leave out: the rest is in.
    CHECK(maskWeights({{{"arm", 0.0f}}}, rig) == Weights{1, 1, 1, 0, 0, 1});
}
