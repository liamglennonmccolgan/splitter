#pragma once
// Private: compiles games' 2D shaders while the game runs. Not on the web, where the browser
// compiles GLSL itself. The engine's own shaders come compiled (see ShaderSource.hpp).

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace splitter::detail {

/// GLSL to SPIR-V. Logs the errors with `name` and the line, and returns nullopt.
std::optional<std::vector<std::uint32_t>> compileFragment(const std::string& glsl,
                                                          std::string_view name);

/// SPIR-V to HLSL (shader model 5.1) or to Metal's language. Not on Android.
std::optional<std::string> translateToHlsl(const std::vector<std::uint32_t>& spirv,
                                           std::string_view name);
std::optional<std::string> translateToMetal(const std::vector<std::uint32_t>& spirv,
                                            std::string_view name);

} // namespace splitter::detail
