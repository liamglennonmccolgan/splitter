#include "render/ShaderCompilerD3D.hpp"

#include "splitter/core/Log.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <d3dcompiler.h>
#endif

namespace splitter::detail {

#ifdef _WIN32

std::optional<std::vector<std::uint8_t>> compileHlslToDxbc(std::string_view source,
                                                           const char* target) {
    static pD3DCompile compile = [] {
        HMODULE module = LoadLibraryW(L"d3dcompiler_47.dll");
        return module == nullptr ? nullptr
                                 : reinterpret_cast<pD3DCompile>(reinterpret_cast<void*>(
                                       GetProcAddress(module, "D3DCompile")));
    }();
    if (compile == nullptr) {
        log::error("d3dcompiler_47.dll is missing; Direct3D 12 shaders cannot be compiled");
        return std::nullopt;
    }
    ID3DBlob* code = nullptr;
    ID3DBlob* errors = nullptr;
    const HRESULT hr = compile(source.data(), source.size(), nullptr, nullptr, nullptr, "main",
                               target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
    if (FAILED(hr) || code == nullptr) {
        log::error("HLSL compile failed: {}",
                   errors != nullptr ? static_cast<const char*>(errors->GetBufferPointer())
                                     : "unknown error");
        if (errors != nullptr) {
            errors->Release();
        }
        if (code != nullptr) {
            code->Release();
        }
        return std::nullopt;
    }
    const auto* bytes = static_cast<const std::uint8_t*>(code->GetBufferPointer());
    std::vector<std::uint8_t> result(bytes, bytes + code->GetBufferSize());
    code->Release();
    if (errors != nullptr) {
        errors->Release();
    }
    return result;
}

#else

std::optional<std::vector<std::uint8_t>> compileHlslToDxbc(std::string_view, const char*) {
    return std::nullopt;
}

#endif

} // namespace splitter::detail
