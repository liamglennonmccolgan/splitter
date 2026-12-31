add_subdirectory(src/fluid)

# Third-party libraries are PRIVATE except SDL3, which apps need for SDL_main.
# Public headers never include any of them.
set(engine_libraries
    nlohmann_json::nlohmann_json splitter_lua splitter_stb splitter_cgltf
    splitter_basis_transcoder splitter_fluid_solvers Jolt box2d
    Recast Detour DetourCrowd SDL3_ttf::SDL3_ttf RmlUi::Core)

# What runs for every entity or draw in every frame: optimized in Debug builds too.
add_subdirectory(optimized)

# Sources are listed by module, in dependency order (see docs/ARCHITECTURE.md). The ones
# missing here are in optimized/CMakeLists.txt.
add_library(splitter_engine
    # core
    src/core/Application.cpp
    src/core/Log.cpp
    # json (private helpers, no public header)
    src/json/Json.cpp
    # platform
    src/platform/FileSystem.cpp
    src/platform/Input.cpp
    src/platform/InputBindings.cpp
    # ecs
    src/ecs/Reflection.cpp
    # ndim
    src/ndim/VecN.cpp
    src/ndim/Polytope.cpp
    src/ndim/Shapes.cpp
    src/ndim/Projection.cpp
    src/ndim/HyperSpace.cpp
    src/ndim/PortalViews.cpp
    src/ndim/HyperSystem.cpp
    # spline
    src/spline/Spline.cpp
    src/spline/SplineCurve.cpp
    src/spline/SplineSystem.cpp
    src/spline/Polygon.cpp
    # assets
    src/assets/AssetManager.cpp
    # loc
    src/loc/Language.cpp
    src/loc/Message.cpp
    src/loc/Localization.cpp
    # terrain
    src/terrain/TerrainData.cpp
    src/terrain/GrayPng.cpp
    src/terrain/TerrainFile.cpp
    src/terrain/TerrainBrush.cpp
    src/terrain/Terrain.cpp
    src/terrain/TerrainSystem.cpp
    # fluid (the simulations themselves are in src/fluid/CMakeLists.txt)
    # render
    src/render/Image.cpp
    src/render/GpuTexture.cpp
    src/render/GpuDevice.cpp
    src/render/GpuTimer.cpp
    src/render/Texture.cpp
    src/render/Components.cpp
    src/render/Text.cpp
    src/render/TextDirection.cpp
    src/render/TextSystem.cpp
    src/render/Mesh.cpp
    src/render/Quality3D.cpp
    src/render/GltfLoader.cpp
    src/render/Components3D.cpp
    src/render/Sky.cpp
    src/render/GpuParticles.cpp
    src/render/ParticleFile.cpp
    src/render/ShaderSource.cpp
    src/render/SoftwareBackend3D.cpp
    src/render/ShaderCompilerD3D.cpp
    src/render/HyperRender.cpp
    src/render/SplineMesh.cpp
    src/render/SplineShape2D.cpp
    # camera
    src/camera/CameraRigs.cpp
    # nav
    src/nav/NavMesh.cpp
    src/nav/GridNav.cpp
    # audio
    src/audio/Audio.cpp
    src/audio/Stream.cpp
    src/audio/Components.cpp
    # scene
    src/scene/Scene.cpp
    src/scene/SplineCopies.cpp
    # net
    src/net/Transport.cpp
    src/net/Session.cpp
    # ui
    src/ui/UiBackend.cpp
    src/ui/UiSystem.cpp
    src/ui/TouchControls.cpp
    # runtime
    src/runtime/Game.cpp
    src/runtime/GameAudio.cpp
    src/runtime/GameInput.cpp
    src/runtime/GameLocalization.cpp
    src/runtime/GameNdim.cpp
    src/runtime/GameSpline.cpp
    src/runtime/GameTouch.cpp
    src/runtime/GameFluid.cpp
    src/runtime/GameTerrain.cpp
    src/runtime/GameGraphics.cpp
    src/runtime/GameProfiler.cpp
    src/runtime/ProfilerOverlay.cpp
    src/runtime/SaveStore.cpp
    # kits
    src/kits/platformer/Platformer.cpp
    src/kits/fps/Fps.cpp
    src/kits/rts/Rts.cpp
)
add_library(Splitter::Engine ALIAS splitter_engine)

# The built-in font ships inside the engine so text works with no assets.
splitter_embed_file(${CMAKE_CURRENT_BINARY_DIR}/generated/DefaultFont.cpp defaultFont
                    ${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/Inter-Regular.otf)
target_sources(splitter_engine PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated/DefaultFont.cpp)

target_include_directories(splitter_engine
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

target_sources(splitter_engine PRIVATE $<TARGET_OBJECTS:splitter_engine_hot>)
target_link_libraries(splitter_engine PUBLIC SDL3::SDL3 PRIVATE ${engine_libraries})
if(ANDROID)
    target_link_libraries(splitter_engine PRIVATE log)
endif()
target_compile_features(splitter_engine PUBLIC cxx_std_20)
target_compile_definitions(splitter_engine PUBLIC ${SPLITTER_DEBUG_DEFINITIONS})
splitter_set_warnings(splitter_engine)
if(EMSCRIPTEN)
    # Save games persist in the browser's IndexedDB (see runtime/SaveStore.cpp).
    target_link_options(splitter_engine INTERFACE -lidbfs.js -lwebsocket.js)
else()
    target_link_libraries(splitter_engine PRIVATE enet splitter_ws)
    # What compiles games' 2D shaders. Browsers do that themselves.
    target_sources(splitter_engine PRIVATE src/render/ShaderCompiler.cpp)
    target_link_libraries(splitter_engine PRIVATE glslang::glslang
                                                  glslang::glslang-default-resource-limits)
    if(NOT ANDROID)
        target_sources(splitter_engine PRIVATE src/render/ShaderTranslate.cpp)
        target_link_libraries(splitter_engine PRIVATE splitter_spirv_cross)
    endif()
endif()

# The editor: a separate library so games that never attach it do not link
# Dear ImGui. It may use the engine's private headers (engine/src).
if(SPLITTER_BUILD_EDITOR)
    add_library(splitter_editor
        src/editor/EditorState.cpp
        src/editor/EditorCamera.cpp
        src/editor/Picking.cpp
        src/editor/Editor.cpp
        src/editor/MenuBar.cpp
        src/editor/ScenePanel.cpp
        src/editor/EditorTerrain.cpp
        src/editor/EditorEffects.cpp
        src/editor/EffectPanel.cpp
        src/editor/CurveWidgets.cpp
        src/editor/SplineTool.cpp
        src/editor/TerrainTool.cpp
        src/editor/HierarchyPanel.cpp
        src/editor/InspectorPanel.cpp
        src/editor/FieldWidgets.cpp
        src/editor/AssetsPanel.cpp
        src/editor/ConsolePanel.cpp
    )
    add_library(Splitter::Editor ALIAS splitter_editor)
    target_include_directories(splitter_editor PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(splitter_editor PUBLIC Splitter::Engine PRIVATE splitter_imgui)
    splitter_set_warnings(splitter_editor)
endif()

# Cooking: compressing a game's assets for release. A separate library so games
# do not link the texture encoder. There is nothing to cook in a browser.
if(SPLITTER_BUILD_COOK AND NOT EMSCRIPTEN)
    add_library(splitter_cook
        src/cook/TextureEncoder.cpp
        src/cook/GltfImages.cpp
        src/cook/Cook.cpp
    )
    add_library(Splitter::Cook ALIAS splitter_cook)
    target_include_directories(splitter_cook PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(splitter_cook
        PUBLIC  Splitter::Engine
        PRIVATE splitter_basis_encoder nlohmann_json::nlohmann_json)
    splitter_set_warnings(splitter_cook)
endif()

# splitter_enable_editor(<target>): lets an app start with --editor. Defines
# SPLITTER_WITH_EDITOR and links the editor when it is built; otherwise the
# app builds without it and ignores the flag.
function(splitter_enable_editor target)
    if(TARGET splitter_editor)
        target_link_libraries(${target} PRIVATE Splitter::Editor)
        target_compile_definitions(${target} PRIVATE SPLITTER_WITH_EDITOR)
    endif()
endfunction()
