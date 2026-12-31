#pragma once

#include <functional>
#include <map>
#include <string>
#include <variant>
#include <vector>

namespace splitter {

/// Settings whose names something else decides, such as the parameters of a shader: each is a few
/// numbers or a text. In data files and Lua a table, where one number needs no list:
///
///     {"amount": 0.3, "edge": [1, 0.5, 0, 1], "noise": "textures/noise.png"}
using NamedValue = std::variant<std::vector<float>, std::string>;
using NamedValues = std::map<std::string, NamedValue, std::less<>>;

} // namespace splitter
