add_executable(splitter_crpg main.cpp)
target_link_libraries(splitter_crpg PRIVATE Splitter::Engine)
target_compile_definitions(splitter_crpg PRIVATE
    SPLITTER_CRPG_ASSETS="${CMAKE_CURRENT_SOURCE_DIR}/assets")
splitter_enable_editor(splitter_crpg)
splitter_set_warnings(splitter_crpg)
