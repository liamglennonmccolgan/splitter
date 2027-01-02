cmake_minimum_required(VERSION 3.24)

project(Splitter
    VERSION 0.1.0
    DESCRIPTION "A versatile, cross-platform C++ game engine"
    LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(SPLITTER_BUILD_TESTS "Build the Splitter unit tests" ON)
option(SPLITTER_BUILD_APPS  "Build sample applications"   ON)
option(SPLITTER_BUILD_EDITOR "Build the editor (Dear ImGui) and --editor in the samples" ON)
option(SPLITTER_BUILD_COOK "Build splitter_cook, which compresses assets for release" ON)
option(SPLITTER_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(SPLITTER_OPTIMIZE_DEBUG
       "Optimize third-party libraries and the engine's hot loops in Debug builds too" ON)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(CompilerWarnings)
include(Web)
include(Android)
include(Ios)
include(Games)
include(OptimizeInDebug)
include(EmbedFile)

add_compile_definitions(${SPLITTER_DEBUG_DEFINITIONS})

# GCC 15.2 gets some sums of products wrong when it may use the processor's fused
# instructions (-march=x86-64-v3, the default on GitHub's Ubuntu 26.04): SDL drew rotated pictures
# in the wrong place. Without fusing it does not, in our code or in the libraries.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|i.86")
    add_compile_options(-ffp-contract=off)
endif()

add_subdirectory(third_party)
add_subdirectory(engine)

if(SPLITTER_BUILD_APPS)
    add_subdirectory(apps/platformer)
    add_subdirectory(apps/fps)
    add_subdirectory(apps/crpg)
    add_subdirectory(apps/rts)
    add_subdirectory(apps/racing)
    add_subdirectory(apps/minigame)
    if(NOT IOS) # these have no touch controls
        add_subdirectory(apps/sandbox)
        add_subdirectory(apps/fluids)
    endif()
    if(NOT EMSCRIPTEN AND NOT IOS)
        if(NOT ANDROID)
            add_subdirectory(apps/player)
        endif()
        add_subdirectory(apps/stress)
    endif()
    if(SPLITTER_BUILD_EDITOR)
        add_subdirectory(apps/editor)
    endif()
    if(TARGET splitter_cook)
        add_subdirectory(apps/cook)
    endif()
endif()

if(SPLITTER_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
