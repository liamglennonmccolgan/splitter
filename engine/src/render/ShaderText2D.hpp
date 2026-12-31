#pragma once
// Private: reads a game's 2D shader and writes the complete GLSL programs around it.
// Plain text work, the same on every platform and without a graphics card.

#include "splitter/render/Shader2D.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace splitter::detail {

struct ShaderText2D {
    std::string name;
    /// The game's code without comments and declarations, on the same lines as in its file.
    std::string body;
    std::vector<ShaderParameter> parameters;
    std::vector<std::string> textures;
    bool usesRegion = false;
};

/// What the engine tells every shader, at the start of its uniform block (std140).
struct ShaderFrame2D {
    float region[4]{0.0f, 0.0f, 1.0f, 1.0f};
    float screen[4]{}; ///< where the picture starts in the render target, then its size
    float imageSize[2]{1.0f, 1.0f};
    float time = 0.0f;
    float unused = 0.0f;
};

/// Logs what is wrong, with file and line, and returns nullopt.
std::optional<ShaderText2D> readShader2D(std::string_view source, std::string_view name);

/// A fragment shader for glslang: Vulkan's GLSL, with SDL's numbering of resources.
std::string vulkanFragment(const ShaderText2D& shader);
/// The same for OpenGL ES 3 and WebGL 2, and the vertex shader that goes with it.
std::string glesFragment(const ShaderText2D& shader);
extern const char* const kGlesVertex;

/// The contents of the uniform block: `frame`, then the values, padded as std140 asks.
/// Values that are missing at the end get their initial value.
void packUniforms(const ShaderText2D& shader, const ShaderFrame2D& frame,
                  const std::vector<float>& values, std::vector<std::byte>& out);

/// "ERROR: 0:12: ..." from a compiler as "shaders/glow.frag:12: ...".
std::string withFileName(std::string_view compilerLog, std::string_view name);

} // namespace splitter::detail
