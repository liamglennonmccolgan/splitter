# The simulations of liquids: loops over thousands of particles or cells, which
# are ten times slower without optimization. They are optimized in Debug builds
# too, or games with water could not be played while they are being made.
#
# This is its own folder so the optimization flags below stay local to it.
# Assigned rather than appended, because MSVC's default Debug flags
# (/Ob0 /Od /RTC1) cannot be combined with /O2.
if(MSVC)
    set(CMAKE_CXX_FLAGS_DEBUG "/O2 /Ob2")
else()
    set(CMAKE_CXX_FLAGS_DEBUG "-g -O2")
endif()

add_library(splitter_fluid_solvers STATIC
    FluidSurface.cpp
    ParticleFluid.cpp
    WaterGrid.cpp
    WaterSurface.cpp
    ../core/Parallel.cpp
    ../render/FluidMeshData.cpp)
target_include_directories(splitter_fluid_solvers
    PUBLIC ${PROJECT_SOURCE_DIR}/engine/include
    PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
target_compile_features(splitter_fluid_solvers PUBLIC cxx_std_20)
set_target_properties(splitter_fluid_solvers PROPERTIES POSITION_INDEPENDENT_CODE ON)
splitter_set_warnings(splitter_fluid_solvers)

# Lets the compiler work on several neighbors of a particle at a time.
if(MSVC)
    set_source_files_properties(ParticleFluid.cpp PROPERTIES COMPILE_OPTIONS "/fp:fast")
else()
    set_source_files_properties(ParticleFluid.cpp PROPERTIES COMPILE_OPTIONS "-O3;-ffast-math")
endif()

if(NOT EMSCRIPTEN)
    find_package(Threads REQUIRED)
    target_link_libraries(splitter_fluid_solvers PUBLIC Threads::Threads)
endif()
