#pragma once

#include "splitter/ecs/NamedValues.hpp"
#include "splitter/render/Texture.hpp"

#include <memory>
#include <string>
#include <vector>

namespace splitter {

namespace detail {
struct ShaderProgram2D;
} // namespace detail

/// One `uniform` of a 2D shader.
struct ShaderParameter {
    std::string name;
    /// How many numbers it takes, 1 to 4.
    int components = 1;
    bool integer = false;
    /// What it is when nobody sets it.
    std::vector<float> initial;
};

/// A program that a game brings to decide the color of every pixel of what it draws in 2D, made
/// by Renderer2D::createShader() from GLSL:
///
///     // Fades to gray.
///     uniform float amount = 1.0;
///
///     vec4 shade() {
///         vec4 color = texture(image, uv) * tint;
///         float gray = dot(color.rgb, vec3(0.3, 0.6, 0.1));
///         return vec4(mix(color.rgb, vec3(gray), amount), color.a);
///     }
///
/// `shade` returns the color, not multiplied by its alpha. It can use:
///
/// - `image`: the picture being drawn; `uv`: the place in it, 0 to 1 over the whole texture;
///   `imageSize`: its size in pixels (vec2)
/// - `tint`: the color it is drawn with
/// - `region`: the part of the texture that is drawn (x, y, width, height, in the units of uv).
///   A shader that mentions it needs a draw call for each different part.
/// - `pixel`: the place on the screen or target in pixels, from the top left; `screenSize`
/// - `time`: seconds since the start
///
/// Its own parameters are `uniform`s of type float, vec2, vec3, vec4, int, or sampler2D (at most
/// 8 of the last). All but textures can have an initial value; without one they are 0.
class Shader2D {
public:
    Shader2D() = default;
    explicit Shader2D(std::shared_ptr<detail::ShaderProgram2D> program)
        : m_program(std::move(program)) {}

    /// In the order of the file, which is the order Renderer2D::setShader() takes them in.
    [[nodiscard]] const std::vector<ShaderParameter>& parameters() const;
    /// The names of its textures (`uniform sampler2D`), in the same way.
    [[nodiscard]] const std::vector<std::string>& textures() const;
    /// The values setShader() takes, from settings by name. Parameters without a setting get their
    /// initial value. Logs settings that do not fit, once each.
    void pack(const NamedValues& settings, std::vector<float>& values) const;

    [[nodiscard]] const std::shared_ptr<detail::ShaderProgram2D>& program() const {
        return m_program;
    }

private:
    std::shared_ptr<detail::ShaderProgram2D> m_program;
};

/// A shader with its settings, as recorded for a frame.
struct ShaderUse2D {
    Shader2D shader;
    std::vector<float> values;
    std::vector<const Texture*> textures;
};

} // namespace splitter
