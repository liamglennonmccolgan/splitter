# splitter_optimize_in_debug()
#
# Turns the optimizer on for Debug builds in the calling folder and the folders it adds,
# keeping debug information and assertions. For code that games lean on every frame but
# that people rarely step through: the third-party libraries, and the engine's own
# innermost loops (engine/optimized). Without it a Debug build of a game with a few
# hundred characters runs at a fraction of the speed.
#
# Configure with -DSPLITTER_OPTIMIZE_DEBUG=OFF to step through that code in a debugger.
#
# The flags are assigned rather than appended, because MSVC's default Debug flags
# (/Ob0 /Od /RTC1) cannot be combined with /O2.
macro(splitter_optimize_in_debug)
    if(SPLITTER_OPTIMIZE_DEBUG)
        if(MSVC)
            set(CMAKE_C_FLAGS_DEBUG "/Zi /O2 /Ob2")
            set(CMAKE_CXX_FLAGS_DEBUG "/Zi /O2 /Ob2")
        else()
            set(CMAKE_C_FLAGS_DEBUG "-g -O2")
            set(CMAKE_CXX_FLAGS_DEBUG "-g -O2")
        endif()
    endif()
endmacro()
