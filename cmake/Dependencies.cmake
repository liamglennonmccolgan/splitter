# Third-party dependencies, pinned to exact release tags.
# Each one is fetched at configure time so a fresh clone builds with only
# CMake and a C++20 compiler installed. Each one also records its license
# notice with splitter_license() (cmake/Licenses.cmake), which the editor lists
# under Help > Third-Party Licenses for games' own credits.
include(FetchContent)

set(FETCHCONTENT_QUIET OFF)

# --- SDL3: windowing, input, audio, and (later) the SDL GPU API -------------
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON  CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
FetchContent_Declare(SDL3
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG        release-3.4.22
    GIT_SHALLOW    TRUE
    SYSTEM)

FetchContent_MakeAvailable(SDL3)
splitter_license(sdl3 NAME "SDL3" VERSION "release-3.4.22" LICENSE "zlib"
    URL "https://libsdl.org" PART engine FILE "${sdl3_SOURCE_DIR}/LICENSE.txt")

# --- SDL_ttf 3: fonts and text, with HarfBuzz shaping ----------------------------
# Its vendored FreeType, HarfBuzz and plutosvg (colour emoji) come as git
# submodules pinned by the tag. Built static, like SDL on desktop.
set(SDLTTF_VENDORED ON  CACHE BOOL "" FORCE)
set(SDLTTF_HARFBUZZ ON  CACHE BOOL "" FORCE)
set(SDLTTF_PLUTOSVG ON  CACHE BOOL "" FORCE)
set(SDLTTF_SAMPLES  OFF CACHE BOOL "" FORCE)
set(SDLTTF_INSTALL  OFF CACHE BOOL "" FORCE)
set(SPLITTER_SAVED_BUILD_SHARED_LIBS ${BUILD_SHARED_LIBS})
set(BUILD_SHARED_LIBS OFF)
FetchContent_Declare(SDL3_ttf
    GIT_REPOSITORY https://github.com/libsdl-org/SDL_ttf.git
    GIT_TAG        release-3.2.2
    GIT_SHALLOW    TRUE
    GIT_SUBMODULES external/freetype external/harfbuzz external/plutosvg external/plutovg
    SYSTEM)
FetchContent_MakeAvailable(SDL3_ttf)
splitter_license(sdl3_ttf NAME "SDL_ttf" VERSION "release-3.2.2" LICENSE "zlib"
    URL "https://github.com/libsdl-org/SDL_ttf" PART engine FILE "${sdl3_ttf_SOURCE_DIR}/LICENSE.txt")
# FreeType is used under the FreeType License (not its GPLv2 option), which asks
# every product to credit it with the year of the FreeType version it uses.
file(STRINGS "${sdl3_ttf_SOURCE_DIR}/external/freetype/include/freetype/freetype.h"
     SPLITTER_FREETYPE_COPYRIGHT REGEX "Copyright \\(C\\) 1996-[0-9]+" LIMIT_COUNT 1)
string(REGEX MATCH "1996-([0-9]+)" _ "${SPLITTER_FREETYPE_COPYRIGHT}")
set(SPLITTER_FREETYPE_YEAR "${CMAKE_MATCH_1}")
file(STRINGS "${sdl3_ttf_SOURCE_DIR}/external/freetype/include/freetype/freetype.h"
     SPLITTER_FREETYPE_VERSION REGEX "#define FREETYPE_(MAJOR|MINOR|PATCH) ")
string(REGEX REPLACE "[^;]*FREETYPE_[A-Z]+ +([0-9]+)[^;]*" "\\1" SPLITTER_FREETYPE_VERSION
       "${SPLITTER_FREETYPE_VERSION}")
string(REPLACE ";" "." SPLITTER_FREETYPE_VERSION "${SPLITTER_FREETYPE_VERSION}")
splitter_license(freetype NAME "FreeType" VERSION "${SPLITTER_FREETYPE_VERSION}"
    LICENSE "FreeType License (FTL)" URL "https://freetype.org" PART engine
    FILE "${sdl3_ttf_SOURCE_DIR}/external/freetype/docs/FTL.TXT"
    CREDIT "Portions of this software are copyright © ${SPLITTER_FREETYPE_YEAR} The FreeType Project (www.freetype.org). All rights reserved.")
splitter_license(harfbuzz NAME "HarfBuzz" VERSION "SDL_ttf's submodule" LICENSE "Old MIT"
    URL "https://harfbuzz.github.io" PART engine
    FILE "${sdl3_ttf_SOURCE_DIR}/external/harfbuzz/COPYING")
splitter_license(plutosvg NAME "plutosvg" VERSION "SDL_ttf's submodule" LICENSE "MIT"
    URL "https://github.com/sammycage/plutosvg" PART engine
    FILE "${sdl3_ttf_SOURCE_DIR}/external/plutosvg/LICENSE")
splitter_license(plutovg NAME "plutovg" VERSION "SDL_ttf's submodule" LICENSE "MIT"
    URL "https://github.com/sammycage/plutovg" PART engine
    FILE "${sdl3_ttf_SOURCE_DIR}/external/plutovg/LICENSE")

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
splitter_license(rmlui NAME "RmlUi" VERSION "6.3" LICENSE "MIT"
    URL "https://github.com/mikke89/RmlUi" PART engine FILE "${rmlui_SOURCE_DIR}/LICENSE.txt")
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
    splitter_license(doctest NAME "doctest" VERSION "v2.5.3" LICENSE "MIT"
        URL "https://github.com/doctest/doctest" PART tests FILE "${doctest_SOURCE_DIR}/LICENSE.txt")
endif()

# --- nlohmann/json: JSON parsing and writing ----------------------------------
# Used only inside engine .cpp files; public headers never include it.
FetchContent_Declare(nlohmann_json
    URL      https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
    URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SYSTEM)
FetchContent_MakeAvailable(nlohmann_json)
splitter_license(nlohmann_json NAME "JSON for Modern C++ (nlohmann/json)" VERSION "v3.12.0"
    LICENSE "MIT" URL "https://github.com/nlohmann/json" PART engine
    FILE "${nlohmann_json_SOURCE_DIR}/LICENSE.MIT")

# --- Lua 5.4: gameplay scripting ------------------------------------------------
# The official repository has no CMake build, so we compile its sources here.
FetchContent_Declare(lua
    GIT_REPOSITORY https://github.com/lua/lua.git
    GIT_TAG        v5.4.8
    GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(lua)
# Lua's repository has no license file; its license is the comment at the end of lua.h.
file(READ "${lua_SOURCE_DIR}/lua.h" SPLITTER_LUA_HEADER)
string(REGEX MATCH "\\* (Copyright \\(C\\) [^\n]*Lua\\.org.*SOFTWARE\\.)" _ "${SPLITTER_LUA_HEADER}")
string(REGEX REPLACE "\n\\* ?" "\n" SPLITTER_LUA_LICENSE "${CMAKE_MATCH_1}")
file(WRITE "${CMAKE_BINARY_DIR}/licenses/lua-LICENSE.txt" "${SPLITTER_LUA_LICENSE}\n")
splitter_license(lua NAME "Lua" VERSION "v5.4.8" LICENSE "MIT" URL "https://www.lua.org"
    PART engine FILE "${CMAKE_BINARY_DIR}/licenses/lua-LICENSE.txt")

file(GLOB SPLITTER_LUA_SOURCES "${lua_SOURCE_DIR}/l*.c")
list(FILTER SPLITTER_LUA_SOURCES EXCLUDE REGEX "/(lua|luac|ltests)\\.c$")
add_library(splitter_lua STATIC ${SPLITTER_LUA_SOURCES})
set_target_properties(splitter_lua PROPERTIES LINKER_LANGUAGE C POSITION_INDEPENDENT_CODE ON)
target_include_directories(splitter_lua SYSTEM PUBLIC "${lua_SOURCE_DIR}")
if(UNIX AND NOT EMSCRIPTEN)
    target_compile_definitions(splitter_lua PRIVATE LUA_USE_POSIX)
    target_link_libraries(splitter_lua PUBLIC m)
endif()

# --- stb: PNG decoding (stb_image) and Ogg Vorbis decoding (stb_vorbis) ---------
# stb has no release tags, so it is pinned to an exact commit.
FetchContent_Declare(stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG        21866938dc8288aec83f31bb02e655a0d3847cd7)
FetchContent_MakeAvailable(stb)
splitter_license(stb NAME "stb (stb_image, stb_vorbis)" VERSION "commit 2186693"
    LICENSE "MIT or public domain" URL "https://github.com/nothings/stb" PART engine
    FILE "${stb_SOURCE_DIR}/LICENSE")

set(SPLITTER_STB_IMPL "${CMAKE_BINARY_DIR}/generated/stb_impl.c")
file(WRITE "${SPLITTER_STB_IMPL}.in" [=[
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#include <stb_image.h>
#include <stb_vorbis.c>
]=])
configure_file("${SPLITTER_STB_IMPL}.in" "${SPLITTER_STB_IMPL}" COPYONLY)
add_library(splitter_stb STATIC "${SPLITTER_STB_IMPL}")
target_include_directories(splitter_stb SYSTEM PUBLIC "${stb_SOURCE_DIR}")
target_compile_definitions(splitter_stb PUBLIC STB_VORBIS_NO_STDIO)

# --- cgltf: glTF 2.0 model loading ------------------------------------------------
# Single-header C parser. Compiled once here; used only inside engine sources.
FetchContent_Declare(cgltf
    GIT_REPOSITORY https://github.com/jkuhlmann/cgltf.git
    GIT_TAG        v1.15
    GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(cgltf)
splitter_license(cgltf NAME "cgltf" VERSION "v1.15" LICENSE "MIT"
    URL "https://github.com/jkuhlmann/cgltf" PART engine FILE "${cgltf_SOURCE_DIR}/LICENSE")

set(SPLITTER_CGLTF_IMPL "${CMAKE_BINARY_DIR}/generated/cgltf_impl.c")
file(WRITE "${SPLITTER_CGLTF_IMPL}.in" [=[
#define CGLTF_IMPLEMENTATION
#include <cgltf.h>
]=])
configure_file("${SPLITTER_CGLTF_IMPL}.in" "${SPLITTER_CGLTF_IMPL}" COPYONLY)
add_library(splitter_cgltf STATIC "${SPLITTER_CGLTF_IMPL}")
target_include_directories(splitter_cgltf SYSTEM PUBLIC "${cgltf_SOURCE_DIR}")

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
splitter_license(jolt NAME "Jolt Physics" VERSION "v5.7.0" LICENSE "MIT"
    URL "https://github.com/jrouwe/JoltPhysics" PART engine FILE "${joltphysics_SOURCE_DIR}/LICENSE")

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
splitter_license(box2d NAME "Box2D" VERSION "v3.2.0" LICENSE "MIT"
    URL "https://box2d.org" PART engine FILE "${box2d_SOURCE_DIR}/LICENSE")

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
splitter_license(recast NAME "Recast & Detour" VERSION "v1.6.0" LICENSE "zlib"
    URL "https://github.com/recastnavigation/recastnavigation" PART engine
    FILE "${recastnavigation_SOURCE_DIR}/License.txt")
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
    splitter_license(imgui NAME "Dear ImGui" VERSION "v1.93.1-docking" LICENSE "MIT"
        URL "https://github.com/ocornut/imgui" PART editor FILE "${imgui_SOURCE_DIR}/LICENSE.txt")
    splitter_license(imguizmo NAME "ImGuizmo" VERSION "commit 5b473bc" LICENSE "MIT"
        URL "https://github.com/CedricGuillemet/ImGuizmo" PART editor
        FILE "${imguizmo_SOURCE_DIR}/LICENSE")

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
