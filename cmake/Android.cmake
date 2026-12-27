# Settings for Android builds, made by Gradle (android/) through the NDK's
# CMake toolchain. On Android a game is not an executable: SDL's Java activity
# loads it as a library and calls its main().

if(ANDROID)
    # Every static library ends up inside a shared library.
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()

# splitter_add_game(<target> <sources>...)
# An executable on desktop and the web; lib<target>.so on Android.
function(splitter_add_game target)
    if(ANDROID)
        add_library(${target} SHARED ${ARGN})
    else()
        add_executable(${target} ${ARGN})
    endif()
endfunction()
