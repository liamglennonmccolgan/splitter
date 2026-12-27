splitter_add_game(splitter_editor_app main.cpp)
set_target_properties(splitter_editor_app PROPERTIES OUTPUT_NAME splitter_editor)
target_link_libraries(splitter_editor_app PRIVATE Splitter::Editor)
target_compile_definitions(splitter_editor_app PRIVATE
    SPLITTER_EDITOR_DEFAULT_ASSETS="${PROJECT_SOURCE_DIR}/apps/crpg/assets")
splitter_set_warnings(splitter_editor_app)
