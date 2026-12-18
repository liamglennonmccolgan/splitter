# Sources are listed by module, in dependency order (see docs/ARCHITECTURE.md).
add_library(splitter_engine
    # core
    src/core/Application.cpp
    src/core/Licenses.cpp
    src/core/Log.cpp
    src/core/Math3D.cpp
    # json (private helpers, no public header)
    src/json/Json.cpp
    # platform
    src/platform/FileSystem.cpp
    src/platform/Input.cpp
    # ecs
    src/ecs/World.cpp
    src/ecs/Hierarchy.cpp
    src/ecs/Reflection.cpp
    # assets
    src/assets/AssetManager.cpp
    # render
    src/render/Texture.cpp
    src/render/Components.cpp
    src/render/Renderer2D.cpp
    src/render/RenderSystem.cpp
    src/render/Text.cpp
    src/render/TextSystem.cpp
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
    # ui
    src/ui/UiBackend.cpp
    src/ui/UiSystem.cpp
    # runtime
    src/runtime/Game.cpp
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

# License notices of linked code (Help > Third-Party Licenses), from the splitter_license() records
# next to each dependency (cmake/Licenses.cmake).
splitter_license(inter NAME "Inter font" VERSION "4.0" LICENSE "SIL Open Font License 1.1"
    URL "https://rsms.me/inter" PART engine
    FILE "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/Inter-LICENSE.txt")
splitter_generate_licenses(${CMAKE_CURRENT_BINARY_DIR}/generated/EngineLicenses.cpp engine
                           engineLicenses)
target_sources(splitter_engine PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated/EngineLicenses.cpp)

target_include_directories(splitter_engine
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

# Third-party libraries are PRIVATE except SDL3, which apps need for SDL_main.
# Public headers never include any of them.
target_link_libraries(splitter_engine
    PUBLIC  SDL3::SDL3
    PRIVATE nlohmann_json::nlohmann_json splitter_lua splitter_stb splitter_cgltf Jolt box2d
            Recast Detour DetourCrowd SDL3_ttf::SDL3_ttf RmlUi::Core)
target_compile_features(splitter_engine PUBLIC cxx_std_20)
splitter_set_warnings(splitter_engine)
if(EMSCRIPTEN)
    # Save games persist in the browser's IndexedDB (see runtime/SaveStore.cpp).
    target_link_options(splitter_engine INTERFACE -lidbfs.js)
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
        src/editor/HierarchyPanel.cpp
        src/editor/InspectorPanel.cpp
        src/editor/FieldWidgets.cpp
        src/editor/AssetsPanel.cpp
        src/editor/ConsolePanel.cpp
        src/editor/LicensesWindow.cpp
    )
    splitter_generate_licenses(${CMAKE_CURRENT_BINARY_DIR}/generated/EditorLicenses.cpp editor
                               editorLicenses)
    target_sources(splitter_editor PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated/EditorLicenses.cpp)
    add_library(Splitter::Editor ALIAS splitter_editor)
    target_include_directories(splitter_editor PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(splitter_editor PUBLIC Splitter::Engine PRIVATE splitter_imgui)
    splitter_set_warnings(splitter_editor)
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
