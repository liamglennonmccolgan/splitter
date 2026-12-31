# Run by cmake/Dependencies.cmake in SDL's source folder.
#
# Lets a game's 2D shaders (SDL_GPURenderState) run with a vertex shader of ours. Direct3D 12 refuses
# a pipeline that mixes old and new shader formats: SDL's own vertex shaders are DXIL, and
# Windows itself can only compile a game's shaders to DXBC. SDL has no setting for it, so
# this adds one: a property of the GPU device, which Shading2D.cpp sets. Without the property, or
# without a game's shader, nothing changes. Remove it once SDL has a way of its own.
set(file "src/render/gpu/SDL_pipeline_gpu.c")
set(before "    pci.vertex_shader = GPU_GetVertexShader(shaders, params->vert_shader);\n")
set(after "${before}    if (params->custom_frag_shader) {
        pci.vertex_shader = (SDL_GPUShader *)SDL_GetPointerProperty(SDL_GetGPUDeviceProperties(device), \"splitter.custom_vertex_shader\", pci.vertex_shader);
    }\n")
file(READ "${file}" source)
string(FIND "${source}" "splitter.custom_vertex_shader" done)
if(done EQUAL -1)
    string(FIND "${source}" "${before}" at)
    if(at EQUAL -1)
        message(FATAL_ERROR "SDL changed: ${file} no longer has the line that cmake/sdl/custom_vertex_shader.cmake edits")
    endif()
    string(REPLACE "${before}" "${after}" source "${source}")
    file(WRITE "${file}" "${source}")
endif()
