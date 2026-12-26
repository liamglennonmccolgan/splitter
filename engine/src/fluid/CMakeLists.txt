# The simulations of liquids: loops over thousands of particles or cells, which
# are ten times slower without optimization. They are optimized in Debug builds
# too, or games with water could not be played while they are being made.
#
# This is its own folder so the optimization flags below stay local to it.
splitter_optimize_in_debug()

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
# The engine needs the CPU features that Jolt does. They round numbers in one instruction.
target_compile_options(splitter_fluid_solvers
    PRIVATE $<TARGET_PROPERTY:Jolt,INTERFACE_COMPILE_OPTIONS>)

# Lets the compiler work on several neighbors of a particle, or nodes of a grid, at a time.
if(MSVC)
    set_source_files_properties(ParticleFluid.cpp PROPERTIES COMPILE_OPTIONS "/fp:fast")
else()
    set_source_files_properties(ParticleFluid.cpp PROPERTIES COMPILE_OPTIONS "-O3;-ffast-math")
    set_source_files_properties(FluidSurface.cpp WaterGrid.cpp ../render/FluidMeshData.cpp
                                PROPERTIES COMPILE_OPTIONS "-O3")
endif()

if(NOT EMSCRIPTEN)
    find_package(Threads REQUIRED)
    target_link_libraries(splitter_fluid_solvers PUBLIC Threads::Threads)
endif()
