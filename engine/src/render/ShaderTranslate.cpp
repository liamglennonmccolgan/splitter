// The only file that uses SPIRV-Cross. Nothing on Linux calls it but the tests, so programs there
// are linked without it.
#include "render/ShaderCompiler.hpp"

#include "splitter/core/Log.hpp"

#include <spirv_hlsl.hpp>
#include <spirv_msl.hpp>

namespace splitter::detail {

std::optional<std::string> translateToHlsl(const std::vector<std::uint32_t>& spirv,
                                           std::string_view name) {
    try {
        spirv_cross::CompilerHLSL compiler(spirv);
        spirv_cross::CompilerHLSL::Options options;
        options.shader_model = 51;
        compiler.set_hlsl_options(options);
        return compiler.compile();
    } catch (const spirv_cross::CompilerError& e) {
        log::error("{}: cannot be turned into HLSL: {}", name, e.what());
        return std::nullopt;
    }
}

std::optional<std::string> translateToMetal(const std::vector<std::uint32_t>& spirv,
                                            std::string_view name) {
    try {
        spirv_cross::CompilerMSL compiler(spirv);
        spirv_cross::CompilerMSL::Options options;
        options.set_msl_version(2, 1);
        options.enable_decoration_binding = true;
        compiler.set_msl_options(options);
        return compiler.compile();
    } catch (const spirv_cross::CompilerError& e) {
        log::error("{}: cannot be turned into Metal's language: {}", name, e.what());
        return std::nullopt;
    }
}

} // namespace splitter::detail
