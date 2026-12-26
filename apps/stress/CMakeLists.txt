# Heavy scenes for measuring the engine. Desktop only: they are for finding what is
# slow, which the web build's numbers would only blur.
add_executable(splitter_stress main.cpp StressGame.hpp)
target_link_libraries(splitter_stress PRIVATE Splitter::Engine)
target_include_directories(splitter_stress PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(splitter_stress PRIVATE
    SPLITTER_STRESS_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
splitter_enable_editor(splitter_stress)
splitter_set_warnings(splitter_stress)
