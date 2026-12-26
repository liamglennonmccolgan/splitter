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

# MSVC's Debug standard library also keeps a list of every iterator, and takes one lock,
# shared by all threads, whenever a container is made, grows, or is cleared. Threads then
# wait for each other: the FPS sample's liquids took 160 ms a frame instead of 1. So
# iterators are not tracked, but indexes are still checked (the hardened library).
#
# Everything that is linked together must agree on this, or the linker reports a mismatch
# of _ITERATOR_DEBUG_LEVEL. The engine passes it on to whatever links it.
set(SPLITTER_DEBUG_DEFINITIONS)
if(MSVC AND SPLITTER_OPTIMIZE_DEBUG)
    set(SPLITTER_DEBUG_DEFINITIONS $<$<CONFIG:Debug>:_ITERATOR_DEBUG_LEVEL=0>)
    if(MSVC_VERSION GREATER_EQUAL 1944)
        list(APPEND SPLITTER_DEBUG_DEFINITIONS $<$<CONFIG:Debug>:_MSVC_STL_HARDENING=1>)
    else() # the older name of the same checks
        list(APPEND SPLITTER_DEBUG_DEFINITIONS $<$<CONFIG:Debug>:_CONTAINER_DEBUG_LEVEL=1>)
    endif()
endif()
