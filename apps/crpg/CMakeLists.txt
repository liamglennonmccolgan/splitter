add_executable(splitter_crpg main.cpp)
target_link_libraries(splitter_crpg PRIVATE Splitter::Engine)
# Native builds read assets from the source tree so edits hot-reload; web
# builds pack them into splitter_crpg.data, mounted at /assets.
if(EMSCRIPTEN)
    set(assets_root "/assets")
else()
    set(assets_root "${CMAKE_CURRENT_SOURCE_DIR}/assets")
endif()
target_compile_definitions(splitter_crpg PRIVATE SPLITTER_CRPG_ASSETS="${assets_root}")
splitter_web_app(splitter_crpg ASSETS ${CMAKE_CURRENT_SOURCE_DIR}/assets)
splitter_enable_editor(splitter_crpg)
splitter_set_warnings(splitter_crpg)
