add_executable(splitter_platformer main.cpp PlatformerGame.hpp)
target_link_libraries(splitter_platformer PRIVATE Splitter::Engine)
target_include_directories(splitter_platformer PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
# Native builds read assets from the source tree so edits hot-reload; web
# builds pack them into splitter_platformer.data, mounted at /assets.
if(EMSCRIPTEN)
    set(assets_root "/assets")
else()
    set(assets_root "${CMAKE_CURRENT_SOURCE_DIR}/assets")
endif()
target_compile_definitions(splitter_platformer PRIVATE SPLITTER_PLATFORMER_ASSETS="${assets_root}")
splitter_web_app(splitter_platformer ASSETS ${CMAKE_CURRENT_SOURCE_DIR}/assets)
splitter_enable_editor(splitter_platformer)
splitter_set_warnings(splitter_platformer)
