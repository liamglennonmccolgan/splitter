#include <splitter/render/AnimationGraph.hpp>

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
    REQUIRE(g->parameters.size() == 5);
    CHECK(g->parameter("$speed") == 0);
    CHECK(g->parameter("$verticalSpeed") == 1);
    CHECK(g->parameters[3].type == AnimationGraph::Parameter::Type::Bool);
    CHECK(g->parameters[3].initial == 1.0f);
    CHECK(g->parameters[4].type == AnimationGraph::Parameter::Type::Trigger);
    CHECK(g->parameter("nope") == -1);

    REQUIRE(g->states.size() == 3);
    CHECK(g->start == g->state("move"));
    const auto& move = g->states[static_cast<std::size_t>(g->state("move"))];
    REQUIRE(move.motions.size() == 3);
    CHECK(move.motions[0].clip == "idle"); // sorted by "at"
    CHECK(move.motions[2].clip == "run");
    CHECK(move.motions[2].speed == 1.5f);
    CHECK(move.blendBy == g->parameter("speed"));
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
