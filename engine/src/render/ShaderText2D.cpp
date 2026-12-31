#include "render/ShaderText2D.hpp"

#include "splitter/core/Log.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace splitter::detail {

namespace {

constexpr std::size_t kMaxTextures = 8;

constexpr std::array<std::string_view, 9> kGiven = {
    "image", "uv", "tint", "region", "pixel", "screenSize", "imageSize", "time", "shade"};

struct Type {
    std::string_view name;
    int components;
    bool integer;
};
constexpr std::array<Type, 5> kTypes = {{{"float", 1, false},
                                         {"vec2", 2, false},
                                         {"vec3", 3, false},
                                         {"vec4", 4, false},
                                         {"int", 1, true}}};

bool isWord(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
}

/// Comments become spaces, so that lines stay where they are.
std::string withoutComments(std::string_view source) {
    std::string out(source);
    for (std::size_t i = 0; i + 1 < out.size(); ++i) {
        if (out[i] != '/' || (out[i + 1] != '/' && out[i + 1] != '*')) {
            continue;
        }
        const bool line = out[i + 1] == '/';
        std::size_t end = line ? out.find('\n', i) : out.find("*/", i + 2);
        end = end == std::string::npos ? out.size() : end + (line ? 0 : 2);
        for (; i < end; ++i) {
            if (out[i] != '\n') {
                out[i] = ' ';
            }
        }
        --i;
    }
    return out;
}

int lineOf(std::string_view text, std::size_t at) {
    return 1 + static_cast<int>(
                   std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(at), '\n'));
}

/// Splits into words, numbers (with their sign), and single other characters.
std::vector<std::string_view> tokensOf(std::string_view text) {
    std::vector<std::string_view> out;
    for (std::size_t i = 0; i < text.size();) {
        if (std::isspace(static_cast<unsigned char>(text[i])) != 0) {
            ++i;
            continue;
        }
        const std::size_t start = i++;
        const char c = text[start];
        const auto digit = [&text](std::size_t at) {
            return at < text.size() && std::isdigit(static_cast<unsigned char>(text[at])) != 0;
        };
        const bool sign = c == '-' || c == '+';
        const std::size_t first = sign ? start + 1 : start;
        if (digit(first) || (first < text.size() && text[first] == '.' && digit(first + 1))) {
            i = first;
            while (i < text.size() && (isWord(text[i]) || text[i] == '.' ||
                                       ((text[i] == '-' || text[i] == '+') &&
                                        (text[i - 1] == 'e' || text[i - 1] == 'E')))) {
                ++i;
            }
        } else if (isWord(c)) {
            while (i < text.size() && isWord(text[i])) {
                ++i;
            }
        }
        out.push_back(text.substr(start, i - start));
    }
    return out;
}

std::optional<float> number(std::string_view token) {
    if (!token.empty() && token.front() == '+') {
        token.remove_prefix(1);
    }
    if (!token.empty() && (token.back() == 'f' || token.back() == 'F')) {
        token.remove_suffix(1);
    }
    // Not std::from_chars for floats, which Apple's library got late.
    const std::string text(token);
    char* end = nullptr;
    const float value = std::strtof(text.c_str(), &end);
    if (text.empty() || end != text.c_str() + text.size()) {
        return std::nullopt;
    }
    return value;
}

/// "0.5", "vec3(1, 0.5, 0)", or "vec3(1)".
std::optional<std::vector<float>> initialValue(const std::vector<std::string_view>& tokens,
                                               std::size_t from, const Type& type) {
    const auto count = static_cast<std::size_t>(type.components);
    if (tokens.size() == from + 1) {
        const auto value = number(tokens[from]);
        return value && count == 1 ? std::optional(std::vector<float>{*value}) : std::nullopt;
    }
    if (tokens.size() < from + 4 || tokens[from] != type.name || tokens[from + 1] != "(" ||
        tokens.back() != ")") {
        return std::nullopt;
    }
    std::vector<float> values;
    for (std::size_t i = from + 2; i + 1 < tokens.size(); i += 2) {
        const auto value = number(tokens[i]);
        const bool last = i + 2 == tokens.size();
        if (!value || (!last && tokens[i + 1] != ",")) {
            return std::nullopt;
        }
        values.push_back(*value);
    }
    if (values.size() == 1) {
        values.resize(count, values.front());
    }
    return values.size() == count ? std::optional(values) : std::nullopt;
}

/// Reads "uniform TYPE NAME [= VALUE]" into `shader`. Returns what is wrong, or "".
std::string readUniform(std::string_view declaration, ShaderText2D& shader) {
    auto tokens = tokensOf(declaration);
    std::erase_if(tokens,
                  [](std::string_view t) { return t == "highp" || t == "mediump" || t == "lowp"; });
    if (tokens.size() < 3) {
        return "a uniform needs a type and a name";
    }
    const std::string name(tokens[2]);
    if (!isWord(name.front()) || std::isdigit(static_cast<unsigned char>(name.front())) != 0) {
        return "a uniform needs a type and a name";
    }
    if (std::find(kGiven.begin(), kGiven.end(), name) != kGiven.end() ||
        name.starts_with("splitter_") || name.starts_with("gl_")) {
        return "the engine has a meaning for '" + name + "': choose another name";
    }
    const bool taken =
        std::find(shader.textures.begin(), shader.textures.end(), name) != shader.textures.end() ||
        std::any_of(shader.parameters.begin(), shader.parameters.end(),
                    [&name](const ShaderParameter& p) { return p.name == name; });
    if (taken) {
        return "there are two uniforms named '" + name + "'";
    }
    if (tokens[1] == "sampler2D") {
        if (tokens.size() > 3) {
            return "declare each texture by itself, without a value";
        }
        if (shader.textures.size() == kMaxTextures) {
            return "a shader can have 8 textures of its own";
        }
        shader.textures.push_back(name);
        return {};
    }
    const auto type = std::find_if(kTypes.begin(), kTypes.end(),
                                   [&tokens](const Type& t) { return t.name == tokens[1]; });
    if (type == kTypes.end()) {
        return "a uniform can be a float, vec2, vec3, vec4, int, or sampler2D, not '" +
               std::string(tokens[1]) + "'";
    }
    ShaderParameter parameter{name, type->components, type->integer, {}};
    parameter.initial.assign(static_cast<std::size_t>(type->components), 0.0f);
    if (tokens.size() > 3) {
        if (tokens[3] != "=") {
            return "declare each uniform by itself: 'uniform float name = 1.0;'";
        }
        auto value = initialValue(tokens, 4, *type);
        if (!value) {
            return "the value of '" + name + "' must be plain numbers, as in vec3(1.0, 0.5, 0.0)";
        }
        parameter.initial = std::move(*value);
    }
    shader.parameters.push_back(std::move(parameter));
    return {};
}

bool mentions(std::string_view code, std::string_view word) {
    for (std::size_t at = code.find(word); at != std::string_view::npos;
         at = code.find(word, at + 1)) {
        const std::size_t end = at + word.size();
        const bool starts = at == 0 || (!isWord(code[at - 1]) && code[at - 1] != '.');
        if (starts && (end == code.size() || !isWord(code[end]))) {
            return true;
        }
    }
    return false;
}

/// The uniform block's members after the engine's own.
std::string parameterBlock(const ShaderText2D& shader) {
    std::string out = "    vec4 region;\n    vec4 splitter_screen;\n    vec2 imageSize;\n"
                      "    float time;\n    float splitter_unused;\n";
    for (const ShaderParameter& p : shader.parameters) {
        const std::string type = p.components > 1 ? "vec" + std::to_string(p.components)
                                 : p.integer      ? "int"
                                                  : "float";
        out += "    " + type + " " + p.name + ";\n";
    }
    return out + "};\n";
}

constexpr std::string_view kGlobals = "vec4 tint;\nvec2 uv;\nvec2 pixel;\nvec2 screenSize;\n";
// The code follows a "#line 1", so errors have the line of the game's file.
constexpr std::string_view kLine = "#line 1\n";

} // namespace

const char* const kGlesVertex = R"(#version 300 es
precision highp float;
uniform vec4 splitter_place; // 2 / width, 2 / height or its negative, and what to add
in vec2 a_position;
in vec4 a_color;
in vec2 a_uv;
out vec4 splitter_color;
out vec2 splitter_uv;
out vec2 splitter_pixel;
void main() {
    splitter_color = a_color;
    splitter_uv = a_uv;
    splitter_pixel = a_position;
    gl_Position = vec4(a_position * splitter_place.xy + splitter_place.zw, 0.0, 1.0);
}
)";

std::optional<ShaderText2D> readShader2D(std::string_view source, std::string_view name) {
    ShaderText2D shader;
    shader.name = name;
    shader.body = withoutComments(source);
    std::string& code = shader.body;
    const auto fail = [&](std::size_t at, std::string_view what) {
        log::error("{}:{}: {}", name, lineOf(code, at), what);
        return std::nullopt;
    };
    for (const std::string_view word : {"#version", "#include"}) {
        if (const auto at = code.find(word); at != std::string::npos) {
            return fail(at, std::string(word) + " cannot be used here: the engine adds what the "
                                                "shader needs");
        }
    }
    int depth = 0;
    for (std::size_t i = 0; i < code.size(); ++i) {
        if (code[i] == '{') {
            ++depth;
        } else if (code[i] == '}') {
            --depth;
        }
        constexpr std::string_view kUniform = "uniform";
        if (depth != 0 || (i > 0 && isWord(code[i - 1])) ||
            code.compare(i, kUniform.size(), kUniform) != 0 ||
            (i + kUniform.size() < code.size() && isWord(code[i + kUniform.size()]))) {
            continue;
        }
        const std::size_t end = code.find(';', i);
        if (end == std::string::npos) {
            return fail(i, "a ';' is missing after this uniform");
        }
        const std::string wrong = readUniform(std::string_view(code).substr(i, end - i), shader);
        if (!wrong.empty()) {
            return fail(i, wrong);
        }
        for (; i <= end; ++i) {
            if (code[i] != '\n') {
                code[i] = ' ';
            }
        }
        --i;
    }
    if (!mentions(code, "shade")) {
        log::error("{}: there is no 'vec4 shade()', which returns the color of a pixel", name);
        return std::nullopt;
    }
    shader.usesRegion = mentions(code, "region");
    return shader;
}

std::string vulkanFragment(const ShaderText2D& shader) {
    std::string out = "#version 450\n"
                      "layout(location = 0) in vec4 splitter_color;\n"
                      "layout(location = 1) in vec2 splitter_uv;\n"
                      "layout(location = 0) out vec4 splitter_out;\n"
                      "layout(set = 2, binding = 0) uniform sampler2D image;\n";
    for (std::size_t i = 0; i < shader.textures.size(); ++i) {
        out += "layout(set = 2, binding = " + std::to_string(i + 1) + ") uniform sampler2D " +
               shader.textures[i] + ";\n";
    }
    out += "layout(set = 3, binding = 0, std140) uniform splitter_Values {\n";
    out += parameterBlock(shader);
    out += kGlobals;
    out += kLine;
    out += shader.body;
    out += "\nvoid main() {\n"
           "    tint = splitter_color;\n"
           "    uv = splitter_uv;\n"
           "    pixel = gl_FragCoord.xy - splitter_screen.xy;\n"
           "    screenSize = splitter_screen.zw;\n"
           "    splitter_out = shade();\n"
           "}\n";
    return out;
}

std::string glesFragment(const ShaderText2D& shader) {
    std::string out = "#version 300 es\n"
                      "precision highp float;\nprecision highp int;\n"
                      "precision highp sampler2D;\n"
                      "in vec4 splitter_color;\nin vec2 splitter_uv;\nin vec2 splitter_pixel;\n"
                      "out vec4 splitter_out;\n"
                      "uniform sampler2D image;\n";
    for (const std::string& texture : shader.textures) {
        out += "uniform sampler2D " + texture + ";\n";
    }
    out += "layout(std140) uniform splitter_Values {\n";
    out += parameterBlock(shader);
    out += kGlobals;
    out += kLine;
    out += shader.body;
    out += "\nvoid main() {\n"
           "    tint = splitter_color;\n"
           "    uv = splitter_uv;\n"
           "    pixel = splitter_pixel;\n"
           "    screenSize = splitter_screen.zw;\n"
           "    splitter_out = shade();\n"
           "}\n";
    return out;
}

void packUniforms(const ShaderText2D& shader, const ShaderFrame2D& frame,
                  const std::vector<float>& values, std::vector<std::byte>& out) {
    out.assign(sizeof(frame), std::byte{});
    std::memcpy(out.data(), &frame, sizeof(frame));
    std::size_t next = 0;
    for (const ShaderParameter& p : shader.parameters) {
        const auto count = static_cast<std::size_t>(p.components);
        const std::size_t align = count == 1 ? 4 : count == 2 ? 8 : 16;
        const std::size_t offset = (out.size() + align - 1) / align * align;
        out.resize(offset + count * 4);
        for (std::size_t i = 0; i < count; ++i) {
            const float value = next + i < values.size() ? values[next + i] : p.initial[i];
            if (p.integer) {
                const auto whole = static_cast<std::int32_t>(value);
                std::memcpy(out.data() + offset + i * 4, &whole, 4);
            } else {
                std::memcpy(out.data() + offset + i * 4, &value, 4);
            }
        }
        next += count;
    }
    out.resize((out.size() + 15) / 16 * 16);
}

std::string withFileName(std::string_view compilerLog, std::string_view name) {
    std::string out;
    while (!compilerLog.empty()) {
        const auto end = std::min(compilerLog.find('\n'), compilerLog.size());
        std::string_view line = compilerLog.substr(0, end);
        compilerLog.remove_prefix(std::min(end + 1, compilerLog.size()));
        constexpr std::string_view kPrefix = "ERROR: 0:";
        if (!line.starts_with(kPrefix)) {
            continue; // blank lines and the count of errors
        }
        line.remove_prefix(kPrefix.size());
        out += out.empty() ? "" : "\n";
        out += std::string(name) + ":" + std::string(line);
    }
    return out.empty() ? std::string(name) + ": the compiler gave no reason" : out;
}

} // namespace splitter::detail
