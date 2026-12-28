splitter_add_game(splitter_crpg main.cpp)
target_link_libraries(splitter_crpg PRIVATE Splitter::Engine)
splitter_game_assets(splitter_crpg SPLITTER_CRPG_ASSETS "${CMAKE_CURRENT_SOURCE_DIR}/assets"
                     TITLE "Splitter Village")
splitter_enable_editor(splitter_crpg)
splitter_set_warnings(splitter_crpg)
