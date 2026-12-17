add_executable(splitter_rts main.cpp RtsGame.hpp)
target_link_libraries(splitter_rts PRIVATE Splitter::Engine)
target_include_directories(splitter_rts PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
# Native builds read assets from the source tree so edits hot-reload; web
# builds pack them into splitter_rts.data, mounted at /assets.
if(EMSCRIPTEN)
    set(assets_root "/assets")
else()
    set(assets_root "${CMAKE_CURRENT_SOURCE_DIR}/assets")
endif()
target_compile_definitions(splitter_rts PRIVATE SPLITTER_RTS_ASSETS="${assets_root}")
splitter_web_app(splitter_rts ASSETS ${CMAKE_CURRENT_SOURCE_DIR}/assets)
splitter_enable_editor(splitter_rts)
splitter_set_warnings(splitter_rts)
