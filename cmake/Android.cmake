# Settings for Android builds, made by Gradle (android/) through the NDK's
# CMake toolchain. On Android a game is not an executable: SDL's Java activity
# loads it as a library and calls its main() (see cmake/Games.cmake).

if(ANDROID)
    # Every static library ends up inside a shared library.
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()
