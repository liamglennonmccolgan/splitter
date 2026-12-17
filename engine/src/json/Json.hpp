#pragma once
// Private JSON helpers shared by engine modules. Not a public header: game code
// talks to the engine through typed APIs, never through nlohmann::json.

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <string_view>

namespace splitter::json {

/// Insertion-ordered JSON value, so files keep their key order when saved.
using Value = nlohmann::ordered_json;

/// Parses `text`. On failure returns nullopt and, if given, sets `error`.
/// Comments are allowed, since these files are edited by people.
std::optional<Value> parse(std::string_view text, std::string* error = nullptr);

/// Writes `value` in Splitter's canonical style: two-space indents, and any
/// array or object that fits within 80 columns kept on a single line. The output always ends with a
/// newline. Writing the result of parsing canonical text reproduces it byte for byte.
std::string write(const Value& value);

/// Shortest decimal text for a float that reads back as the same float.
/// Stored as a double so it prints without float-to-double noise (0.1f stays "0.1").
double cleanFloat(float value);

} // namespace splitter::json
