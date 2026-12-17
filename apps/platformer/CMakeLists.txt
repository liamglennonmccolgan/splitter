add_executable(splitter_platformer main.cpp PlatformerGame.hpp)
target_link_libraries(splitter_platformer PRIVATE Splitter::Engine)
target_include_directories(splitter_platformer PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(splitter_platformer PRIVATE
    SPLITTER_PLATFORMER_ASSETS="${CMAKE_CURRENT_SOURCE_DIR}/assets")
splitter_enable_editor(splitter_platformer)
splitter_set_warnings(splitter_platformer)
