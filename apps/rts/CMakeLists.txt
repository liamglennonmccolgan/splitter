add_executable(splitter_rts main.cpp RtsGame.hpp)
target_link_libraries(splitter_rts PRIVATE Splitter::Engine)
target_include_directories(splitter_rts PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(splitter_rts PRIVATE
    SPLITTER_RTS_ASSETS="${CMAKE_CURRENT_SOURCE_DIR}/assets")
splitter_enable_editor(splitter_rts)
splitter_set_warnings(splitter_rts)
