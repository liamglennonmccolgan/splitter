# A game with no C++ of its own: the player, with this folder's assets.
splitter_add_game(splitter_minigame ../player/main.cpp)
target_link_libraries(splitter_minigame PRIVATE Splitter::Engine)
splitter_game_assets(splitter_minigame SPLITTER_GAME_ASSETS "${CMAKE_CURRENT_SOURCE_DIR}/assets"
                     TITLE "Splitter Minigame")
splitter_enable_editor(splitter_minigame)
splitter_set_warnings(splitter_minigame)
