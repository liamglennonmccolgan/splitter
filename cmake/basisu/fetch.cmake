# Downloads Basis Universal's sources at one tag: cmake -DTAG=... -DCOMMIT=...
# -DDIR=... -P fetch.cmake. Its repository holds over 300 MB of test images and
# binaries, so this checks out only the three source folders we compile.
find_package(Git REQUIRED)

function(run)
    execute_process(COMMAND ${ARGV} RESULT_VARIABLE result)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "Fetching Basis Universal failed: ${ARGV}")
    endif()
endfunction()

file(REMOVE_RECURSE "${DIR}")
run("${GIT_EXECUTABLE}" -c advice.detachedHead=false clone --quiet --depth 1 --filter=blob:none
    --no-checkout --branch "${TAG}"
    https://github.com/BinomialLLC/basis_universal.git "${DIR}")
run("${GIT_EXECUTABLE}" -C "${DIR}" sparse-checkout set transcoder encoder zstd LICENSES)
run("${GIT_EXECUTABLE}" -C "${DIR}" -c advice.detachedHead=false checkout --quiet "${COMMIT}")
