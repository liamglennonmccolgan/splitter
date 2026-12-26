# The third-party libraries (cmake/Dependencies.cmake), in a folder of their own so that
# the optimization flags stay local to them.
splitter_optimize_in_debug()
include(Dependencies)

# The tests use a CMake script that comes with doctest.
if(SPLITTER_BUILD_TESTS)
    set(doctest_SOURCE_DIR "${doctest_SOURCE_DIR}" PARENT_SCOPE)
endif()
