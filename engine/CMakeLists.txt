# Sources are listed by module, in dependency order (see docs/ARCHITECTURE.md).
add_library(splitter_engine
    # core
    src/core/Application.cpp
    src/core/Log.cpp
    src/core/Math3D.cpp
    # json (private helpers, no public header)
    src/json/Json.cpp
    # platform
    src/platform/FileSystem.cpp
    src/platform/Input.cpp
    # ecs
    src/ecs/World.cpp
    src/ecs/Reflection.cpp
    # assets
    src/assets/AssetManager.cpp
    # render
    src/render/Texture.cpp
    src/render/Components.cpp
    src/render/Renderer2D.cpp
    src/render/RenderSystem.cpp
    src/render/Mesh.cpp
    src/render/GltfLoader.cpp
    src/render/Components3D.cpp
    src/render/Renderer3D.cpp
    src/render/GpuBackend3D.cpp
    src/render/SoftwareBackend3D.cpp
    src/render/ShaderCompilerD3D.cpp
    src/render/RenderSystem3D.cpp
    # camera
    src/camera/CameraRigs.cpp
    # physics
    src/physics/Physics.cpp
    src/physics/Physics2D.cpp
    # nav
    src/nav/NavMesh.cpp
    src/nav/Navigation.cpp
    src/nav/GridNav.cpp
    # audio
    src/audio/Audio.cpp
    # script
    src/script/ScriptEngine.cpp
    src/script/LuaBindings.cpp
    # scene
    src/scene/Scene.cpp
    # runtime
    src/runtime/Game.cpp
    # kits
    src/kits/platformer/Platformer.cpp
    src/kits/fps/Fps.cpp
    src/kits/rts/Rts.cpp
)
add_library(Splitter::Engine ALIAS splitter_engine)

target_include_directories(splitter_engine
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

# Third-party libraries are PRIVATE except SDL3, which apps need for SDL_main.
# Public headers never include any of them.
target_link_libraries(splitter_engine
    PUBLIC  SDL3::SDL3
    PRIVATE nlohmann_json::nlohmann_json splitter_lua splitter_stb splitter_cgltf Jolt box2d
            Recast Detour DetourCrowd)
target_compile_features(splitter_engine PUBLIC cxx_std_20)
splitter_set_warnings(splitter_engine)
