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
option(SPLITTER_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(CompilerWarnings)
include(Web)
include(Licenses)
# Splitter's own notice comes first on every game's credits screen.
splitter_license(splitter NAME "Splitter" VERSION "${PROJECT_VERSION}" LICENSE "MIT"
    URL "https://github.com/liamglennonmccolgan/splitter" PART engine
    FILE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
include(Dependencies)
include(EmbedFile)

add_subdirectory(engine)

if(SPLITTER_BUILD_APPS)
    add_subdirectory(apps/sandbox)
    add_subdirectory(apps/platformer)
    add_subdirectory(apps/fps)
    add_subdirectory(apps/crpg)
    add_subdirectory(apps/rts)
    if(SPLITTER_BUILD_EDITOR)
        add_subdirectory(apps/editor)
    endif()
endif()

if(SPLITTER_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
