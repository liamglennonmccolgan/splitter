# Settings for web builds (Emscripten). Included before the dependencies so
# every library, ours and third-party, is compiled the same way.
#
# - Native WebAssembly exceptions (-fwasm-exceptions): nlohmann/json reports
#   parse errors by throwing. Supported by every current browser and Node.
# - Memory grows on demand, so large scenes do not need a fixed heap size.
# - WebGL 2, which 2D shaders need. Every browser has had it since 2021.
# - No threads: SharedArrayBuffer needs special server headers (COOP/COEP),
#   so the default build runs everything, including Jolt, on one thread.
if(EMSCRIPTEN)
    add_compile_options(-fwasm-exceptions)
    add_link_options(-fwasm-exceptions -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1MB)
    add_link_options(-sMIN_WEBGL_VERSION=2 -sMAX_WEBGL_VERSION=2)
endif()

# splitter_web_app(<target> [ASSETS <dir>])
# Makes a sample runnable in a browser: <target>.html next to <target>.js,
# with <dir> packed into <target>.data and mounted at /assets. Does nothing in
# native builds.
function(splitter_web_app target)
    cmake_parse_arguments(ARG "" "ASSETS" "" ${ARGN})
    if(NOT EMSCRIPTEN)
        return()
    endif()
    target_link_options(${target} PRIVATE -sENVIRONMENT=web,node)
    if(ARG_ASSETS)
        target_link_options(${target} PRIVATE "--preload-file=${ARG_ASSETS}@/assets")
        # A directory timestamp misses edits to existing nested scripts and scenes.
        file(GLOB_RECURSE packed_assets CONFIGURE_DEPENDS "${ARG_ASSETS}/*")
        set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${ARG_ASSETS}" ${packed_assets})
    endif()
    get_target_property(output_name ${target} OUTPUT_NAME)
    if(NOT output_name)
        set(output_name ${target})
    endif()
    set(SPLITTER_WEB_TITLE ${output_name})
    set(SPLITTER_WEB_SCRIPT ${output_name}.js)
    configure_file(${PROJECT_SOURCE_DIR}/web/shell.html
                   ${CMAKE_CURRENT_BINARY_DIR}/${output_name}.html @ONLY)
endfunction()
