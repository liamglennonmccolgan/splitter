# Run by cmake/Dependencies.cmake in SDL's source folder, for iOS builds only.
#
# SDL's GPU API refuses Apple's simulators, because they report an older GPU than SDL needs. They
# hand the work to the Mac's GPU, though, which does all that SDL asks. Without this, 3D games
# in a simulator would show the software renderer rather than what a phone shows. Nothing changes on
# real devices. Remove it once SDL lets simulators in.
set(file "src/gpu/metal/SDL_gpu_metal.m")
set(before "#elif defined(SDL_PLATFORM_VISIONOS)\n        hasHardwareSupport = true;")
set(after "#elif defined(SDL_PLATFORM_VISIONOS) || TARGET_OS_SIMULATOR\n        hasHardwareSupport = true;")
file(READ "${file}" source)
string(FIND "${source}" "${after}" done)
if(done EQUAL -1)
    string(FIND "${source}" "${before}" at)
    if(at EQUAL -1)
        message(FATAL_ERROR "SDL changed: ${file} no longer has the check that cmake/sdl/simulator.cmake edits")
    endif()
    string(REPLACE "${before}" "${after}" source "${source}")
    file(WRITE "${file}" "${source}")
endif()
