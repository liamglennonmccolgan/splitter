# Sources are listed by module, in dependency order (see docs/ARCHITECTURE.md).
add_library(splitter_engine
    # core
    src/core/Application.cpp
    src/core/Log.cpp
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
)
add_library(Splitter::Engine ALIAS splitter_engine)

target_include_directories(splitter_engine
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

# Third-party libraries are PRIVATE except SDL3, which apps need for SDL_main.
# Public headers never include any of them.
target_link_libraries(splitter_engine
    PUBLIC  SDL3::SDL3
    PRIVATE nlohmann_json::nlohmann_json splitter_lua splitter_stb)
target_compile_features(splitter_engine PUBLIC cxx_std_20)
splitter_set_warnings(splitter_engine)
