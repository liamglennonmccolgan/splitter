splitter_add_game(splitter_crpg main.cpp)
target_link_libraries(splitter_crpg PRIVATE Splitter::Engine)
# Native builds read assets from the source tree so edits hot-reload; web
# builds pack them into splitter_crpg.data, mounted at /assets; Android packs
# them into the APK's assets (android/app/build.gradle), read with an empty root.
if(EMSCRIPTEN)
    set(assets_root "/assets")
elseif(ANDROID)
    set(assets_root "")
else()
    set(assets_root "${CMAKE_CURRENT_SOURCE_DIR}/assets")
endif()
target_compile_definitions(splitter_crpg PRIVATE SPLITTER_CRPG_ASSETS="${assets_root}")
splitter_web_app(splitter_crpg ASSETS ${CMAKE_CURRENT_SOURCE_DIR}/assets)
splitter_enable_editor(splitter_crpg)
splitter_set_warnings(splitter_crpg)
