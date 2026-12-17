# Settings for Android builds, made by Gradle (android/) through the NDK's
# CMake toolchain. On Android a game is not an executable: SDL's Java activity
# loads it as libmain.so and calls its main().

if(ANDROID)
    # Every static library ends up inside a shared library.
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    # Gradle builds one app at a time and puts every library in one folder,
    # so only the game it asks for is named libmain.so.
    set(SPLITTER_ANDROID_GAME "" CACHE STRING "The game target Gradle is packaging")
endif()

# splitter_add_game(<target> <sources>...)
# An executable on desktop and the web; libmain.so on Android.
function(splitter_add_game target)
    if(ANDROID)
        add_library(${target} SHARED ${ARGN})
        if(target STREQUAL SPLITTER_ANDROID_GAME)
            set_target_properties(${target} PROPERTIES OUTPUT_NAME main)
        endif()
    else()
        add_executable(${target} ${ARGN})
    endif()
endfunction()
