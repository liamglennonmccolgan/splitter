splitter_add_game(splitter_fluids main.cpp)
target_link_libraries(splitter_fluids PRIVATE Splitter::Engine)
splitter_game_assets(splitter_fluids SPLITTER_FLUIDS_ASSETS "${CMAKE_CURRENT_SOURCE_DIR}/assets"
                     TITLE "Splitter Fluids")
splitter_enable_editor(splitter_fluids)
splitter_set_warnings(splitter_fluids)
