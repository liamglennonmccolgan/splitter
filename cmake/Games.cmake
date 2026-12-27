# How a game becomes a program on each platform.

# splitter_add_game(<target> <sources>...)
# An executable on desktop and the web, lib<target>.so on Android, and an app bundle on iOS.
function(splitter_add_game target)
    if(ANDROID)
        add_library(${target} SHARED ${ARGN})
    else()
        add_executable(${target} ${ARGN})
    endif()
    if(NOT IOS)
        # main() is the real one. On iOS SDL's is: it starts UIKit, which calls the game's.
        target_compile_definitions(${target} PRIVATE SDL_MAIN_HANDLED)
    endif()
endfunction()

# splitter_game_assets(<target> <definition> <dir> TITLE <name>)
# Gives a game its assets, and defines <definition> as the place where it finds them:
# - desktop: the source folder, so that edits hot-reload;
# - web: /assets, packed into <target>.data;
# - Android: the root of the APK's assets, where android/app/build.gradle packs them;
# - iOS: a folder in the app bundle, by name.
# TITLE is the name under the app's icon on iOS (android/app/build.gradle has Android's).
function(splitter_game_assets target definition folder)
    cmake_parse_arguments(ARG "" "TITLE" "" ${ARGN})
    if(EMSCRIPTEN)
        set(root "/assets")
        splitter_web_app(${target} ASSETS "${folder}")
    elseif(ANDROID)
        set(root "")
    elseif(IOS)
        string(REGEX REPLACE "^splitter_" "" name ${target})
        if(SPLITTER_COOKED AND IS_DIRECTORY "${SPLITTER_COOKED}/${name}")
            set(folder "${SPLITTER_COOKED}/${name}")
        endif()
        get_filename_component(root "${folder}" NAME)
        splitter_ios_app(${target} TITLE "${ARG_TITLE}" ASSETS "${folder}")
    else()
        set(root "${folder}")
    endif()
    target_compile_definitions(${target} PRIVATE ${definition}="${root}")
endfunction()
