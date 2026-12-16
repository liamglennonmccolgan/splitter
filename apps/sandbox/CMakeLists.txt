add_executable(splitter_sandbox main.cpp)
target_link_libraries(splitter_sandbox PRIVATE Splitter::Engine)
splitter_set_warnings(splitter_sandbox)
