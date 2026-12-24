add_executable(splitter_fluids main.cpp)
target_link_libraries(splitter_fluids PRIVATE Splitter::Engine)
# Native builds read assets from the source tree so edits hot-reload; web
# builds pack them into splitter_fluids.data, mounted at /assets.
if(EMSCRIPTEN)
    set(assets_root "/assets")
else()
    set(assets_root "${CMAKE_CURRENT_SOURCE_DIR}/assets")
endif()
target_compile_definitions(splitter_fluids PRIVATE SPLITTER_FLUIDS_ASSETS="${assets_root}")
splitter_web_app(splitter_fluids ASSETS ${CMAKE_CURRENT_SOURCE_DIR}/assets)
splitter_enable_editor(splitter_fluids)
splitter_set_warnings(splitter_fluids)
