#pragma once

#include <SDL3/SDL_platform_defines.h>

namespace splitter::detail {

/// Whether this build is an app for phones and tablets: it fills the screen, starts with touch in
/// use, and reads its assets from inside the app, where nothing changes them.
#if defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS)
inline constexpr bool kPhone = true;
#else
inline constexpr bool kPhone = false;
#endif

} // namespace splitter::detail
