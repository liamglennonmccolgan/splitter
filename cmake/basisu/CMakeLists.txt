# Basis Universal, compiled from its sources: its own CMake build makes a
# command-line tool and samples, and sets global flags we do not want.
#
# - splitter_basis_transcoder: KTX2 to GPU formats. Linked into the engine.
# - splitter_basis_encoder: images to KTX2. Linked into Splitter::Cook only,
#   so shipped games never carry it.
#
# This is its own folder so the optimization flags below stay local to it.

# Encoding without optimization takes minutes, so these libraries are optimized
# even in Debug builds. Assigned rather than appended, because MSVC's default
# Debug flags (/Ob0 /Od /RTC1) cannot be combined with /O2.
if(MSVC)
    set(CMAKE_C_FLAGS_DEBUG "/O2 /Ob2")
    set(CMAKE_CXX_FLAGS_DEBUG "/O2 /Ob2")
else()
    set(CMAKE_C_FLAGS_DEBUG "-g -O2")
    set(CMAKE_CXX_FLAGS_DEBUG "-g -O2")
endif()

# The browser never encodes, so web builds take only the Zstandard decoder.
if(EMSCRIPTEN)
    set(zstd_source "${basisu_SOURCE_DIR}/zstd/zstddeclib.c")
else()
    set(zstd_source "${basisu_SOURCE_DIR}/zstd/zstd.c")
endif()

add_library(splitter_basis_transcoder STATIC
    "${basisu_SOURCE_DIR}/transcoder/basisu_transcoder.cpp" "${zstd_source}")
target_include_directories(splitter_basis_transcoder SYSTEM PUBLIC
    "${basisu_SOURCE_DIR}/transcoder" "${basisu_SOURCE_DIR}/zstd")
# Formats no Splitter platform can sample through SDL GPU are left out.
target_compile_definitions(splitter_basis_transcoder PUBLIC
    BASISD_SUPPORT_KTX2=1 BASISD_SUPPORT_KTX2_ZSTD=1
    BASISD_SUPPORT_PVRTC1=0 BASISD_SUPPORT_PVRTC2=0 BASISD_SUPPORT_ATC=0
    BASISD_SUPPORT_FXT1=0 BASISD_SUPPORT_ETC2_EAC_RG11=0)

set(basis_targets splitter_basis_transcoder)

if(SPLITTER_BUILD_COOK AND NOT EMSCRIPTEN)
    set(encoder "${basisu_SOURCE_DIR}/encoder")
    add_library(splitter_basis_encoder STATIC
        "${encoder}/basisu_backend.cpp"
        "${encoder}/basisu_basis_file.cpp"
        "${encoder}/basisu_comp.cpp"
        "${encoder}/basisu_enc.cpp"
        "${encoder}/basisu_etc.cpp"
        "${encoder}/basisu_frontend.cpp"
        "${encoder}/basisu_gpu_texture.cpp"
        "${encoder}/basisu_pvrtc1_4.cpp"
        "${encoder}/basisu_resampler.cpp"
        "${encoder}/basisu_resample_filters.cpp"
        "${encoder}/basisu_ssim.cpp"
        "${encoder}/basisu_uastc_enc.cpp"
        "${encoder}/basisu_bc7enc.cpp"
        "${encoder}/basisu_kernels_sse.cpp"
        "${encoder}/basisu_opencl.cpp"
        "${encoder}/basisu_uastc_hdr_4x4_enc.cpp"
        "${encoder}/basisu_astc_hdr_6x6_enc.cpp"
        "${encoder}/basisu_astc_hdr_common.cpp"
        "${encoder}/basisu_astc_ldr_common.cpp"
        "${encoder}/basisu_astc_ldr_encode.cpp"
        "${encoder}/basisu_tinyexr.cpp"
        "${encoder}/jpgd.cpp"
        "${encoder}/pvpngreader.cpp"
        "${encoder}/3rdparty/android_astc_decomp.cpp")
    target_include_directories(splitter_basis_encoder SYSTEM PUBLIC "${encoder}")
    target_compile_definitions(splitter_basis_encoder PUBLIC
        BASISU_SUPPORT_SSE=0 BASISU_SUPPORT_OPENCL=0)
    find_package(Threads REQUIRED)
    target_link_libraries(splitter_basis_encoder PUBLIC splitter_basis_transcoder Threads::Threads)
    list(APPEND basis_targets splitter_basis_encoder)
endif()

foreach(target IN LISTS basis_targets)
    set_target_properties(${target} PROPERTIES POSITION_INDEPENDENT_CODE ON)
    if(MSVC)
        target_compile_options(${target} PRIVATE /w /bigobj)
        target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        # Its authors require -fno-strict-aliasing.
        target_compile_options(${target} PRIVATE -w -fno-strict-aliasing)
    endif()
endforeach()
