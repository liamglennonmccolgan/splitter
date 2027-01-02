# The parts of the engine that run for every entity, draw, or script call in every frame.
# Unoptimized they take several times as long, and games are played in Debug builds while
# they are being made, so these are optimized there too. In a folder of its own because
# that keeps the flags local. Add a source here when the profiler says that it matters,
# and configure with -DSPLITTER_OPTIMIZE_DEBUG=OFF to step through one of them.
splitter_optimize_in_debug()

add_library(splitter_engine_hot OBJECT
    # core
    ../src/core/Math3D.cpp
    ../src/core/Profiler.cpp
    # ecs
    ../src/ecs/World.cpp
    ../src/ecs/Hierarchy.cpp
    # terrain
    ../src/terrain/Foliage.cpp
    # fluid
    ../src/fluid/FluidSystem.cpp
    ../src/fluid/FluidSystemQueries.cpp
    # render
    ../src/render/Renderer2D.cpp
    ../src/render/RenderSystem.cpp
    ../src/render/Shader2D.cpp
    ../src/render/ShaderText2D.cpp
    ../src/render/Shading2D.cpp
    ../src/render/GlShading2D.cpp
    ../src/render/Animation.cpp
    ../src/render/AnimationGraph.cpp
    ../src/render/DrawList.cpp
    ../src/render/Renderer3D.cpp
    ../src/render/Particles.cpp
    ../src/render/GpuBackend3D.cpp
    ../src/render/ParticleLayers2D.cpp
    ../src/render/RenderSystem3D.cpp
    ../src/render/TerrainScene.cpp
    ../src/render/FluidScene.cpp
    # physics
    ../src/physics/Physics.cpp
    ../src/physics/JoltFluidSolids.cpp
    ../src/physics/Box2DFluidSolids.cpp
    ../src/physics/Physics2D.cpp
    # nav
    ../src/nav/Crowd.cpp
    ../src/nav/Navigation.cpp
    ../src/nav/NavMesh.cpp
    # script
    ../src/script/ScriptEngine.cpp
    ../src/script/LuaBindings.cpp
)
target_include_directories(splitter_engine_hot PRIVATE ../include ../src)
target_link_libraries(splitter_engine_hot PRIVATE SDL3::SDL3 ${engine_libraries})
target_compile_features(splitter_engine_hot PRIVATE cxx_std_20)
splitter_set_warnings(splitter_engine_hot)
