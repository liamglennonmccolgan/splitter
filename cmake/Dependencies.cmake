# Third-party dependencies, pinned to exact release tags.
# Each one is fetched at configure time so a fresh clone builds with only
# CMake and a C++20 compiler installed.
include(FetchContent)

if(NOT EMSCRIPTEN)
    FetchContent_Declare(enet GIT_REPOSITORY https://github.com/lsalzman/enet.git
                         GIT_TAG v1.3.18 GIT_SHALLOW TRUE)
    FetchContent_Declare(civetweb GIT_REPOSITORY https://github.com/civetweb/civetweb.git
                         GIT_TAG v1.16 GIT_SHALLOW TRUE SOURCE_SUBDIR unused)
    set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
    FetchContent_MakeAvailable(enet civetweb)
    unset(CMAKE_POLICY_VERSION_MINIMUM)
    target_include_directories(enet SYSTEM PUBLIC ${enet_SOURCE_DIR}/include)
    add_library(splitter_ws STATIC ${civetweb_SOURCE_DIR}/src/civetweb.c)
    target_include_directories(splitter_ws SYSTEM PUBLIC ${civetweb_SOURCE_DIR}/include)
    target_compile_definitions(splitter_ws PRIVATE USE_WEBSOCKET NO_SSL NO_CGI NO_FILES NO_CACHING)
    find_package(Threads REQUIRED)
    target_link_libraries(splitter_ws PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
    if(WIN32)
        target_link_libraries(enet PRIVATE ws2_32 winmm)
        target_link_libraries(splitter_ws PRIVATE ws2_32)
    endif()
endif()

set(FETCHCONTENT_QUIET OFF)

# --- SDL3: windowing, input, audio, and (later) the SDL GPU API -------------
# Static everywhere except Android, where SDL's Java side loads libSDL3.so and
# calls into it through JNI (a static SDL would lose those unreferenced symbols).
if(ANDROID)
    set(SDL_SHARED ON  CACHE BOOL "" FORCE)
    set(SDL_STATIC OFF CACHE BOOL "" FORCE)
else()
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON  CACHE BOOL "" FORCE)
endif()
# See the script: 2D shaders on Direct3D 12 need it.
set(SPLITTER_SDL_PATCH PATCH_COMMAND
    "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_LIST_DIR}/sdl/custom_vertex_shader.cmake")
if(IOS)
    # The App Store asks for a reason for every app that can reach the camera or Bluetooth, used
    # or not. Game controllers do not need the latter: they come through Apple's framework.
    set(SDL_CAMERA OFF CACHE BOOL "" FORCE)
    set(SDL_HIDAPI OFF CACHE BOOL "" FORCE)
    list(APPEND SPLITTER_SDL_PATCH
         COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_LIST_DIR}/sdl/simulator.cmake")
endif()
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
FetchContent_Declare(SDL3
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG        release-3.4.22
    GIT_SHALLOW    TRUE
    ${SPLITTER_SDL_PATCH}
    SYSTEM)

FetchContent_MakeAvailable(SDL3)

# --- SDL_ttf 3: fonts and text, with HarfBuzz shaping ----------------------------
# Its vendored FreeType, HarfBuzz and plutosvg (colour emoji) come as git
# submodules pinned by the tag. Built static, like SDL on desktop.
set(SDLTTF_VENDORED ON  CACHE BOOL "" FORCE)
set(SDLTTF_HARFBUZZ ON  CACHE BOOL "" FORCE)
set(SDLTTF_PLUTOSVG ON  CACHE BOOL "" FORCE)
set(SDLTTF_SAMPLES  OFF CACHE BOOL "" FORCE)
set(SDLTTF_INSTALL  OFF CACHE BOOL "" FORCE)
if(IOS)
    # HarfBuzz looks for macOS's version of this second way to shape text, which we do not use.
    set(HB_HAVE_CORETEXT OFF CACHE BOOL "" FORCE)
endif()
set(SPLITTER_SAVED_BUILD_SHARED_LIBS ${BUILD_SHARED_LIBS})
set(BUILD_SHARED_LIBS OFF)
FetchContent_Declare(SDL3_ttf
    GIT_REPOSITORY https://github.com/libsdl-org/SDL_ttf.git
    GIT_TAG        release-3.2.2
    GIT_SHALLOW    TRUE
    GIT_SUBMODULES external/freetype external/harfbuzz external/plutosvg external/plutovg
    SYSTEM)
FetchContent_MakeAvailable(SDL3_ttf)

# RmlUi: game UI from HTML/CSS-like documents. Its font engine uses the
# FreeType that SDL_ttf just built (target Freetype::Freetype), so the system
# FreeType is never searched for.
set(RMLUI_FONT_ENGINE "freetype" CACHE STRING "" FORCE)
set(RMLUI_SAMPLES OFF CACHE BOOL "" FORCE)
set(RMLUI_LUA_BINDINGS OFF CACHE BOOL "" FORCE)
set(RMLUI_PRECOMPILED_HEADERS OFF CACHE BOOL "" FORCE)
set(RMLUI_COMPILER_OPTIONS OFF CACHE BOOL "" FORCE)
set(CMAKE_DISABLE_FIND_PACKAGE_Freetype ON)
FetchContent_Declare(RmlUi
    GIT_REPOSITORY https://github.com/mikke89/RmlUi.git
    GIT_TAG        6.3
    GIT_SHALLOW    TRUE
    SYSTEM)
FetchContent_MakeAvailable(RmlUi)
unset(CMAKE_DISABLE_FIND_PACKAGE_Freetype)
set(BUILD_SHARED_LIBS ${SPLITTER_SAVED_BUILD_SHARED_LIBS})

# --- doctest: unit testing ---------------------------------------------------
if(SPLITTER_BUILD_TESTS)
    FetchContent_Declare(doctest
        GIT_REPOSITORY https://github.com/doctest/doctest.git
        GIT_TAG        v2.5.3
        GIT_SHALLOW    TRUE
        SYSTEM)
    FetchContent_MakeAvailable(doctest)
endif()

# --- nlohmann/json: JSON parsing and writing ----------------------------------
# Used only inside engine .cpp files; public headers never include it.
FetchContent_Declare(nlohmann_json
    URL      https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
    URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SYSTEM)
FetchContent_MakeAvailable(nlohmann_json)

# --- Lua 5.4: gameplay scripting ------------------------------------------------
# The official repository has no CMake build, so we compile its sources here.
FetchContent_Declare(lua
    GIT_REPOSITORY https://github.com/lua/lua.git
    GIT_TAG        v5.4.8
    GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(lua)

file(GLOB SPLITTER_LUA_SOURCES "${lua_SOURCE_DIR}/l*.c")
list(FILTER SPLITTER_LUA_SOURCES EXCLUDE REGEX "/(lua|luac|ltests)\\.c$")
add_library(splitter_lua STATIC ${SPLITTER_LUA_SOURCES})
set_target_properties(splitter_lua PROPERTIES LINKER_LANGUAGE C POSITION_INDEPENDENT_CODE ON)
target_include_directories(splitter_lua SYSTEM PUBLIC "${lua_SOURCE_DIR}")
if(UNIX AND NOT EMSCRIPTEN)
    # On iOS the same, but without os.execute, which it does not have.
    target_compile_definitions(splitter_lua PRIVATE $<IF:$<BOOL:${IOS}>,LUA_USE_IOS,LUA_USE_POSIX>)
    target_link_libraries(splitter_lua PUBLIC m)
endif()

# --- stb: PNG/JPEG/HDR decoding (stb_image), PNG writing (stb_image_write), and Ogg
# Vorbis decoding (stb_vorbis) ----------------------------------------------------
# stb has no release tags, so it is pinned to an exact commit.
FetchContent_Declare(stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG        21866938dc8288aec83f31bb02e655a0d3847cd7)
FetchContent_MakeAvailable(stb)

set(SPLITTER_STB_IMPL "${CMAKE_BINARY_DIR}/generated/stb_impl.c")
file(WRITE "${SPLITTER_STB_IMPL}.in" [=[
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_HDR
#define STBI_NO_STDIO
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include <stb_image.h>
#include <stb_image_write.h>
#include <stb_vorbis.c>
]=])
configure_file("${SPLITTER_STB_IMPL}.in" "${SPLITTER_STB_IMPL}" COPYONLY)
add_library(splitter_stb STATIC "${SPLITTER_STB_IMPL}")
target_include_directories(splitter_stb SYSTEM PUBLIC "${stb_SOURCE_DIR}")

# --- Basis Universal: compressed textures (KTX2) -------------------------------------
# One compressed file that turns into whatever format the GPU samples (BC1, BC7,
# ASTC) as it loads. Only fetched here; cmake/basisu builds the parts we use.
FetchContent_Declare(basisu
    DOWNLOAD_COMMAND "${CMAKE_COMMAND}" -DTAG=v2_1_0r
                     -DCOMMIT=e4f439fc9545b6a9e1fd26fc7ffd0c682c4b96d4 -DDIR=<SOURCE_DIR>
                     -P "${CMAKE_CURRENT_LIST_DIR}/basisu/fetch.cmake"
    SOURCE_SUBDIR    no-cmake-build)
FetchContent_MakeAvailable(basisu)
add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/basisu" "${CMAKE_BINARY_DIR}/basisu")

# --- cgltf: glTF 2.0 model loading ------------------------------------------------
# Single-header C parser. Compiled once here; used only inside engine sources.
FetchContent_Declare(cgltf
    GIT_REPOSITORY https://github.com/jkuhlmann/cgltf.git
    GIT_TAG        v1.15
    GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(cgltf)

set(SPLITTER_CGLTF_IMPL "${CMAKE_BINARY_DIR}/generated/cgltf_impl.c")
file(WRITE "${SPLITTER_CGLTF_IMPL}.in" [=[
#define CGLTF_IMPLEMENTATION
#include <cgltf.h>
]=])
configure_file("${SPLITTER_CGLTF_IMPL}.in" "${SPLITTER_CGLTF_IMPL}" COPYONLY)
add_library(splitter_cgltf STATIC "${SPLITTER_CGLTF_IMPL}")
target_include_directories(splitter_cgltf SYSTEM PUBLIC "${cgltf_SOURCE_DIR}")

# --- glslang and SPIRV-Cross: games' 2D shaders ---------------------------------------
# glslang compiles GLSL to SPIR-V when a shader is loaded; SPIRV-Cross turns that into HLSL for
# Direct3D and MSL for Metal. Used only by engine/src/render/ShaderCompiler.cpp and
# ShaderTranslate.cpp, and linked only where the graphics API needs them. The web takes GLSL as it is.
if(NOT EMSCRIPTEN)
    foreach(option ENABLE_GLSLANG_BINARIES ENABLE_HLSL ENABLE_OPT ENABLE_PCH BUILD_EXTERNAL
                   GLSLANG_TESTS GLSLANG_ENABLE_INSTALL)
        set(${option} OFF CACHE BOOL "" FORCE)
    endforeach()
    set(SPLITTER_SAVED_BUILD_SHARED_LIBS ${BUILD_SHARED_LIBS})
    set(BUILD_SHARED_LIBS OFF)
    FetchContent_Declare(glslang
        GIT_REPOSITORY https://github.com/KhronosGroup/glslang.git
        GIT_TAG        vulkan-sdk-1.4.370.0
        GIT_SHALLOW    TRUE
        SYSTEM)
    FetchContent_MakeAvailable(glslang)
    set(BUILD_SHARED_LIBS ${SPLITTER_SAVED_BUILD_SHARED_LIBS})
endif()
if(NOT EMSCRIPTEN AND NOT ANDROID)
    FetchContent_Declare(spirv_cross
        GIT_REPOSITORY https://github.com/KhronosGroup/SPIRV-Cross.git
        GIT_TAG        vulkan-sdk-1.4.370.0
        GIT_SHALLOW    TRUE
        # Only fetch it: its own build adds a program, tests, and four targets we do not use.
        SOURCE_SUBDIR  no-cmake-build)
    FetchContent_MakeAvailable(spirv_cross)
    set(files spirv_cross spirv_cross_parsed_ir spirv_parser spirv_cfg spirv_glsl spirv_hlsl spirv_msl)
    list(TRANSFORM files PREPEND "${spirv_cross_SOURCE_DIR}/")
    list(TRANSFORM files APPEND ".cpp")
    add_library(splitter_spirv_cross STATIC ${files})
    target_include_directories(splitter_spirv_cross SYSTEM PUBLIC "${spirv_cross_SOURCE_DIR}")
    set_target_properties(splitter_spirv_cross PROPERTIES POSITION_INDEPENDENT_CODE ON
                          CXX_STANDARD 17) # it captures "this" in a way that C++20 warns about
endif()

# --- Jolt Physics: 3D rigid bodies, characters, ray casts ---------------------------
# Used only inside engine/src/physics; public headers never include it.
# Built for broadly compatible CPUs (SSE4.2, no AVX) so binaries run on any
# x86-64 machine from the last decade; ARM builds ignore these switches.
set(JOLT_OPTIONS
    USE_STATIC_MSVC_RUNTIME_LIBRARY=OFF  # match the rest of the build (/MD)
    CPP_RTTI_ENABLED=ON                  # our sources derive from Jolt interfaces with RTTI on
    ENABLE_ALL_WARNINGS=OFF
    INTERPROCEDURAL_OPTIMIZATION=OFF
    OVERRIDE_CXX_FLAGS=OFF
    FLOATING_POINT_EXCEPTIONS_ENABLED=OFF
    ENABLE_INSTALL=OFF
    ENABLE_OBJECT_STREAM=OFF
    DEBUG_RENDERER_IN_DEBUG_AND_RELEASE=OFF
    PROFILER_IN_DEBUG_AND_RELEASE=OFF
    GENERATE_DEBUG_SYMBOLS=OFF
    JPH_USE_DX12=OFF JPH_USE_VK=OFF JPH_USE_MTL=OFF JPH_USE_CPU_COMPUTE=OFF
    USE_AVX=OFF USE_AVX2=OFF USE_LZCNT=OFF USE_TZCNT=OFF USE_F16C=OFF USE_FMADD=OFF)
foreach(option IN LISTS JOLT_OPTIONS)
    string(REPLACE "=" ";" pair "${option}")
    list(GET pair 0 name)
    list(GET pair 1 value)
    set(${name} ${value} CACHE BOOL "" FORCE)
endforeach()
FetchContent_Declare(JoltPhysics
    GIT_REPOSITORY https://github.com/jrouwe/JoltPhysics.git
    GIT_TAG        v5.7.0
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  Build
    SYSTEM)
FetchContent_MakeAvailable(JoltPhysics)

# --- Box2D: 2D rigid bodies, ray casts, sensors ---------------------------------
# Used only inside engine/src/physics; public headers never include it. As a
# FetchContent dependency it builds just the library (no samples or tests).
# Its wide SIMD solver picks AVX2 at run time, so binaries still run on any x86-64 CPU.
set(BOX2D_COMPILE_WARNING_AS_ERROR OFF CACHE BOOL "" FORCE)
FetchContent_Declare(box2d
    GIT_REPOSITORY https://github.com/erincatto/box2d.git
    GIT_TAG        v3.2.0
    GIT_SHALLOW    TRUE
    SYSTEM)
FetchContent_MakeAvailable(box2d)

# --- Recast & Detour: navigation meshes, path finding, crowds -------------------------
# Recast builds a navmesh from level triangles; Detour answers path queries on it;
# DetourCrowd steers many agents with local avoidance. Used only inside
# engine/src/nav. 64-bit polygon references let very large tiled worlds fit.
set(RECASTNAVIGATION_DEMO OFF CACHE BOOL "" FORCE)
set(RECASTNAVIGATION_TESTS OFF CACHE BOOL "" FORCE)
set(RECASTNAVIGATION_EXAMPLES OFF CACHE BOOL "" FORCE)
set(RECASTNAVIGATION_DT_POLYREF64 ON CACHE BOOL "" FORCE)
FetchContent_Declare(recastnavigation
    GIT_REPOSITORY https://github.com/recastnavigation/recastnavigation.git
    GIT_TAG        v1.6.0
    GIT_SHALLOW    TRUE
    SYSTEM)
# Its CMakeLists asks for CMake 3.1, which CMake 4 refuses without this.
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
FetchContent_MakeAvailable(recastnavigation)
unset(CMAKE_POLICY_VERSION_MINIMUM)

# --- Dear ImGui + ImGuizmo: the editor's UI and transform gizmos ---------------------
# Only the editor (engine/src/editor, target Splitter::Editor) uses them, so
# games that do not link the editor never carry them. The docking branch's
# tagged releases add dockable panels, which an editor layout needs.
# ImGuizmo has had no release tag since 2021, so it is pinned to a commit.
if(SPLITTER_BUILD_EDITOR)
    FetchContent_Declare(imgui
        GIT_REPOSITORY https://github.com/ocornut/imgui.git
        GIT_TAG        v1.93.1-docking
        GIT_SHALLOW    TRUE)
    FetchContent_Declare(imguizmo
        GIT_REPOSITORY https://github.com/CedricGuillemet/ImGuizmo.git
        GIT_TAG        5b473bc30438dc128520b90b688745bca85c4a91
        # Only fetch it: its own CMake build (examples, extra widgets) is not wanted.
        SOURCE_SUBDIR  no-cmake-build)
    FetchContent_MakeAvailable(imgui imguizmo)

    add_library(splitter_imgui STATIC
        "${imgui_SOURCE_DIR}/imgui.cpp"
        "${imgui_SOURCE_DIR}/imgui_demo.cpp"
        "${imgui_SOURCE_DIR}/imgui_draw.cpp"
        "${imgui_SOURCE_DIR}/imgui_tables.cpp"
        "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
        "${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp"
        "${imgui_SOURCE_DIR}/backends/imgui_impl_sdlrenderer3.cpp"
        "${imgui_SOURCE_DIR}/backends/imgui_impl_null.cpp"
        "${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp"
        "${imguizmo_SOURCE_DIR}/src/ImGuizmo.cpp")
    target_include_directories(splitter_imgui SYSTEM PUBLIC
        "${imgui_SOURCE_DIR}" "${imgui_SOURCE_DIR}/backends" "${imgui_SOURCE_DIR}/misc/cpp"
        "${imguizmo_SOURCE_DIR}/src")
    # 32-bit draw indices: big scenes overflow ImGui's default 16-bit ones in one window.
    target_compile_definitions(splitter_imgui PUBLIC "ImDrawIdx=unsigned int")
    target_link_libraries(splitter_imgui PUBLIC SDL3::SDL3)
    set_target_properties(splitter_imgui PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()
