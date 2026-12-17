#include "json/Json.hpp"

#include <doctest/doctest.h>

using splitter::json::Value;

TEST_CASE("canonical JSON keeps short scalar groups on one line") {
    const auto doc = splitter::json::parse(R"({"b": {"x": 1.5, "y": 2.0}, "a": [1, 2, 3],
        "long": ["aaaaaaaaaaaaaaaaaaaa", "bbbbbbbbbbbbbbbbbbbb", "cccccccccccccccccccc", "dddd"],
        "empty": {}})");
    REQUIRE(doc.has_value());
    const std::string text = splitter::json::write(*doc);
    CHECK(text == R"({
  "b": {"x": 1.5, "y": 2.0},
  "a": [1, 2, 3],
  "long": [
    "aaaaaaaaaaaaaaaaaaaa",
    "bbbbbbbbbbbbbbbbbbbb",
    "cccccccccccccccccccc",
    "dddd"
  ],
  "empty": {}
}
)");
    CHECK(splitter::json::write(*splitter::json::parse(text)) == text);
}

TEST_CASE("JSON allows comments and reports parse errors") {
    CHECK(splitter::json::parse("{\"a\": 1 // note\n}").has_value());
    std::string error;
    CHECK_FALSE(splitter::json::parse("{\"a\": }", &error).has_value());
    CHECK_FALSE(error.empty());
}

TEST_CASE("floats are written without float-to-double noise") {
    CHECK(Value(splitter::json::cleanFloat(0.1f)).dump() == "0.1");
    CHECK(Value(splitter::json::cleanFloat(3.0f)).dump() == "3.0");
}
