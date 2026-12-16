add_library(splitter_engine
    src/core/Application.cpp
    src/core/Log.cpp
)
add_library(Splitter::Engine ALIAS splitter_engine)

target_include_directories(splitter_engine PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include)

target_link_libraries(splitter_engine PUBLIC SDL3::SDL3)
target_compile_features(splitter_engine PUBLIC cxx_std_20)
splitter_set_warnings(splitter_engine)
