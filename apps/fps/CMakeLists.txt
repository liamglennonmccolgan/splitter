splitter_add_game(splitter_fps main.cpp FpsGame.hpp)
target_link_libraries(splitter_fps PRIVATE Splitter::Engine)
target_include_directories(splitter_fps PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
splitter_game_assets(splitter_fps SPLITTER_FPS_ASSETS "${CMAKE_CURRENT_SOURCE_DIR}/assets"
                     TITLE "Splitter FPS Room")
splitter_enable_editor(splitter_fps)
splitter_set_warnings(splitter_fps)
