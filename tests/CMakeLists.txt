# One test executable, with files mirroring the engine's module folders.
add_executable(splitter_tests
    test_main.cpp
    core/test_application.cpp
    core/test_math3d.cpp
    core/test_profiler.cpp
    json/test_json.cpp
    platform/test_input.cpp
    ecs/test_world.cpp
    ecs/test_hierarchy.cpp
    ndim/test_polytope.cpp
    ndim/test_hyperspace.cpp
    spline/test_spline.cpp
    terrain/test_terrain_data.cpp
    terrain/test_terrain_draw.cpp
    terrain/test_terrain_world.cpp
    assets/test_assets.cpp
    loc/test_language.cpp
    loc/test_localization.cpp
    render/test_renderer.cpp
    render/test_text.cpp
    ui/test_touch_controls.cpp
    ui/test_touch_game.cpp
    ui/test_ui.cpp
    render/test_mesh.cpp
    render/test_compressed_textures.cpp
    render/test_draw_list.cpp
    render/test_renderer3d.cpp
    render/test_animation.cpp
    render/test_animation_graph.cpp
    render/test_pbr.cpp
    render/test_lighting.cpp
    render/test_quality.cpp
    render/test_render_target.cpp
    render/test_shader2d.cpp
    render/test_render_quality.cpp
    render/test_gpu_particles.cpp
    render/test_particles.cpp
    render/test_spline_mesh.cpp
    camera/test_camera_rigs.cpp
    fluid/test_particle_fluid.cpp
    fluid/test_water_grid.cpp
    fluid/test_fluid_physics.cpp
    fluid/test_fluid_system.cpp
    render/test_fluid_draw.cpp
    physics/test_physics.cpp
    physics/test_physics2d.cpp
    nav/test_navigation.cpp
    nav/test_gridnav.cpp
    runtime/test_game3d.cpp
    runtime/test_game_physics.cpp
    runtime/test_game_scripts.cpp
    runtime/test_game_nav.cpp
    runtime/test_game_tools.cpp
    runtime/test_profiler_game.cpp
    runtime/test_save_games.cpp
    runtime/test_rebinding.cpp
    runtime/test_localization_game.cpp
    runtime/test_hierarchy_game.cpp
    runtime/test_animation_game.cpp
    runtime/test_animation_graph_game.cpp
    runtime/test_animation_layers_game.cpp
    runtime/test_hyperspace_game.cpp
    runtime/test_spline_game.cpp
    runtime/test_terrain_game.cpp
    runtime/test_fluid_game.cpp
    audio/test_audio.cpp
    script/test_script.cpp
    scene/test_spline_copies.cpp
    scene/test_scene.cpp
    scene/test_prefabs.cpp
    scene/test_hierarchy_scenes.cpp
    kits/test_platformer.cpp
    kits/test_rts.cpp
    apps/test_platformer_sample.cpp
    net/test_network.cpp
    apps/test_fps_sample.cpp
    apps/test_crpg_sample.cpp
    apps/test_racing_sample.cpp
    apps/test_minigame_sample.cpp
    apps/test_fluids_sample.cpp
    apps/test_rts_sample.cpp
    apps/test_stress_scenes.cpp
)

target_link_libraries(splitter_tests PRIVATE Splitter::Engine doctest::doctest nlohmann_json::nlohmann_json)
# Tests may use the engine's private helpers (engine/src) and the sample game.
target_include_directories(splitter_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${PROJECT_SOURCE_DIR}/engine/src
    ${PROJECT_SOURCE_DIR}/apps/platformer
    ${PROJECT_SOURCE_DIR}/apps/fps
    ${PROJECT_SOURCE_DIR}/apps/rts)
# DOCTEST_CONFIG_USE_STD_HEADERS makes doctest include <ostream>, which MSVC needs
# to print std::string_view values in failed checks.
target_compile_definitions(splitter_tests PRIVATE
    SPLITTER_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
    DOCTEST_CONFIG_USE_STD_HEADERS)
splitter_set_warnings(splitter_tests)

if(EMSCRIPTEN)
    # The tests run under Node (CMake's emulator for Emscripten) and read the
    # samples' assets straight from the source tree through NODERAWFS.
    target_link_options(splitter_tests PRIVATE -sNODERAWFS=1 -sENVIRONMENT=node -sEXIT_RUNTIME=1)
endif()

if(TARGET splitter_cook)
    target_sources(splitter_tests PRIVATE cook/test_cook.cpp)
    target_link_libraries(splitter_tests PRIVATE Splitter::Cook)
endif()

if(TARGET splitter_editor)
    target_sources(splitter_tests PRIVATE
        editor/test_editor_spline.cpp
        editor/test_editor_state.cpp
    editor/test_fluid_editor.cpp
        editor/test_editor_terrain.cpp
        editor/test_editor_effects.cpp
        editor/test_editor_camera.cpp
        editor/test_editor_ui.cpp)
    target_link_libraries(splitter_tests PRIVATE Splitter::Editor splitter_imgui)
endif()

# CTest gets test names through CMake lists, where a semicolon splits one test
# into two filters that match nothing and "pass".
get_target_property(test_sources splitter_tests SOURCES)
foreach(source IN LISTS test_sources)
    file(STRINGS ${source} bad_names REGEX "TEST_CASE\\(\"[^\"]*;")
    if(bad_names)
        message(FATAL_ERROR "${source}: test names cannot contain ';': ${bad_names}")
    endif()
endforeach()

# Register every doctest case as its own CTest test, so a crash names the case
# that caused it and the others still run.
include(${doctest_SOURCE_DIR}/scripts/cmake/doctest.cmake)
doctest_discover_tests(splitter_tests)

if(SPLITTER_BUILD_APPS)
    # Smoke tests: the sample apps must start and exit cleanly without a display.
    # They run in their build folder, where web builds keep their packed assets.
    add_test(NAME sandbox_headless_smoke
             COMMAND splitter_sandbox --headless --frames 60
             WORKING_DIRECTORY $<TARGET_FILE_DIR:splitter_sandbox>)
    add_test(NAME platformer_headless_smoke
             COMMAND splitter_platformer --headless --frames 120
             WORKING_DIRECTORY $<TARGET_FILE_DIR:splitter_platformer>)
    add_test(NAME fps_headless_smoke
             COMMAND splitter_fps --headless --frames 120
             WORKING_DIRECTORY $<TARGET_FILE_DIR:splitter_fps>)
    add_test(NAME crpg_headless_smoke
             COMMAND splitter_crpg --headless --frames 120
             WORKING_DIRECTORY $<TARGET_FILE_DIR:splitter_crpg>)
    add_test(NAME fluids_headless_smoke
             COMMAND splitter_fluids --headless --frames 120
             WORKING_DIRECTORY $<TARGET_FILE_DIR:splitter_fluids>)
    add_test(NAME rts_headless_smoke
             COMMAND splitter_rts --headless --frames 120
             WORKING_DIRECTORY $<TARGET_FILE_DIR:splitter_rts>)
    add_test(NAME racing_headless_smoke
             COMMAND splitter_racing --headless --frames 120
             WORKING_DIRECTORY $<TARGET_FILE_DIR:splitter_racing>)
    add_test(NAME minigame_headless_smoke
             COMMAND splitter_minigame --headless --frames 120
             WORKING_DIRECTORY $<TARGET_FILE_DIR:splitter_minigame>)
    if(TARGET splitter_player)
        # A game with nothing compiled for it, by a path relative to where it is run from.
        add_test(NAME player_headless_smoke
                 COMMAND splitter_player --assets apps/racing/assets --headless --frames 60
                 WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
    endif()
    if(TARGET splitter_stress)
        foreach(scene battle horde demolition city flood storm swarm)
            add_test(NAME stress_${scene}_headless_smoke
                     COMMAND splitter_stress --scene ${scene} --scale 0.1 --headless --frames 60)
        endforeach()
    endif()
    if(TARGET splitter_editor_app)
        add_test(NAME editor_headless_smoke
                 COMMAND splitter_editor_app --headless --frames 120 --select hero)
        add_test(NAME platformer_editor_headless_smoke
                 COMMAND splitter_platformer --headless --frames 120 --editor --play)
    endif()
endif()
