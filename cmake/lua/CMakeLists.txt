# Lua, from the sources that cmake/Dependencies.cmake fetched.
#
# This is its own folder so the optimization flags below stay local to it.
# Scripts run several times slower on an unoptimized interpreter, so it is
# optimized in Debug builds too. Assigned rather than appended, because MSVC's
# default Debug flags (/Ob0 /Od /RTC1) cannot be combined with /O2.
if(MSVC)
    set(CMAKE_C_FLAGS_DEBUG "/O2 /Ob2")
else()
    set(CMAKE_C_FLAGS_DEBUG "-g -O2")
endif()

file(GLOB SPLITTER_LUA_SOURCES "${lua_SOURCE_DIR}/l*.c")
list(FILTER SPLITTER_LUA_SOURCES EXCLUDE REGEX "/(lua|luac|ltests)\\.c$")
add_library(splitter_lua STATIC ${SPLITTER_LUA_SOURCES})
set_target_properties(splitter_lua PROPERTIES LINKER_LANGUAGE C POSITION_INDEPENDENT_CODE ON)
target_include_directories(splitter_lua SYSTEM PUBLIC "${lua_SOURCE_DIR}")
if(UNIX AND NOT EMSCRIPTEN)
    target_compile_definitions(splitter_lua PRIVATE LUA_USE_POSIX)
    target_link_libraries(splitter_lua PUBLIC m)
endif()
