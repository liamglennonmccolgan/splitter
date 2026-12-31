#include "render/ShaderCompiler.hpp"

#include "render/ShaderText2D.hpp"
#include "splitter/core/Log.hpp"

#include <SPIRV/GlslangToSpv.h>
#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>

namespace splitter::detail {

std::optional<std::vector<std::uint32_t>> compileFragment(const std::string& glsl,
                                                          std::string_view name) {
    static const bool ready = glslang::InitializeProcess();
    if (!ready) {
        log::error("{}: the shader compiler does not start", name);
        return std::nullopt;
    }
    glslang::TShader shader(EShLangFragment);
    const char* text = glsl.c_str();
    shader.setStrings(&text, 1);
    shader.setEnvInput(glslang::EShSourceGlsl, EShLangFragment, glslang::EShClientVulkan, 100);
    shader.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_0);
    shader.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_0);
    constexpr auto kMessages = static_cast<EShMessages>(EShMsgSpvRules | EShMsgVulkanRules);
    if (!shader.parse(GetDefaultResources(), 450, false, kMessages)) {
        log::error("{}", withFileName(shader.getInfoLog(), name));
        return std::nullopt;
    }
    glslang::TProgram program;
    program.addShader(&shader);
    if (!program.link(kMessages)) {
        log::error("{}", withFileName(program.getInfoLog(), name));
        return std::nullopt;
    }
    std::vector<std::uint32_t> spirv;
    glslang::GlslangToSpv(*program.getIntermediate(EShLangFragment), spirv);
    return spirv;
}

} // namespace splitter::detail
