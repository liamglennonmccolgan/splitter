splitter_add_game(splitter_fps main.cpp FpsGame.hpp)
target_link_libraries(splitter_fps PRIVATE Splitter::Engine)
target_include_directories(splitter_fps PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
# Native builds read assets from the source tree so edits hot-reload; web
# builds pack them into splitter_fps.data, mounted at /assets; Android packs
# them into the APK's assets (android/app/build.gradle), read with an empty root.
if(EMSCRIPTEN)
    set(assets_root "/assets")
elseif(ANDROID)
    set(assets_root "")
else()
    set(assets_root "${CMAKE_CURRENT_SOURCE_DIR}/assets")
endif()
target_compile_definitions(splitter_fps PRIVATE SPLITTER_FPS_ASSETS="${assets_root}")
splitter_web_app(splitter_fps ASSETS ${CMAKE_CURRENT_SOURCE_DIR}/assets)
splitter_enable_editor(splitter_fps)
splitter_set_warnings(splitter_fps)
