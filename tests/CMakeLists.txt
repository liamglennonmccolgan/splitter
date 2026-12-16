add_executable(splitter_tests
    test_main.cpp
    core/test_application.cpp
)
target_link_libraries(splitter_tests PRIVATE Splitter::Engine doctest::doctest)
splitter_set_warnings(splitter_tests)

add_test(NAME splitter_tests COMMAND splitter_tests)

if(SPLITTER_BUILD_APPS)
    # Smoke test: the sample app must start and exit cleanly without a display.
    add_test(NAME sandbox_headless_smoke
             COMMAND splitter_sandbox --headless --frames 60)
endif()
