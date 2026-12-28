splitter_add_game(splitter_platformer main.cpp PlatformerGame.hpp)
target_link_libraries(splitter_platformer PRIVATE Splitter::Engine)
target_include_directories(splitter_platformer PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
splitter_game_assets(splitter_platformer SPLITTER_PLATFORMER_ASSETS "${CMAKE_CURRENT_SOURCE_DIR}/assets"
                     TITLE "Splitter Platformer")
splitter_enable_editor(splitter_platformer)
splitter_set_warnings(splitter_platformer)
