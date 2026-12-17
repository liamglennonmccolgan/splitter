#pragma once
// Private: compiles HLSL to DXBC at run time on Windows, for the Direct3D 12
// backend. Uses d3dcompiler_47.dll, which ships with Windows 10 and later, so
// no shader compiler is needed at build time.

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace splitter::detail {

/// `target` is "vs_5_1" or "ps_5_1". Returns nullopt (and logs) on failure or
/// on platforms other than Windows.
std::optional<std::vector<std::uint8_t>> compileHlslToDxbc(std::string_view source,
                                                           const char* target);

} // namespace splitter::detail
