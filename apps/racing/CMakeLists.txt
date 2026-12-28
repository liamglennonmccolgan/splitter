# A game with no C++ of its own: the player, with this folder's assets.
splitter_add_game(splitter_racing ../player/main.cpp)
target_link_libraries(splitter_racing PRIVATE Splitter::Engine)
splitter_game_assets(splitter_racing SPLITTER_GAME_ASSETS "${CMAKE_CURRENT_SOURCE_DIR}/assets"
                     TITLE "Splitter Racing")
splitter_enable_editor(splitter_racing)
splitter_set_warnings(splitter_racing)
