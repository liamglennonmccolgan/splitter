# Third-party dependencies, pinned to exact release tags.
# Each one is fetched at configure time so a fresh clone builds with only
# CMake and a C++20 compiler installed.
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

# --- doctest: unit testing ---------------------------------------------------
if(SPLITTER_BUILD_TESTS)
    FetchContent_Declare(doctest
        GIT_REPOSITORY https://github.com/doctest/doctest.git
        GIT_TAG        v2.5.3
        GIT_SHALLOW    TRUE
        SYSTEM)
    FetchContent_MakeAvailable(doctest)
endif()
