#pragma once

#include "splitter/platform/Input.hpp"

namespace splitter {

/// The key at an SDL_Scancode position, or Key::Unknown.
Key keyFromScancode(int code);

} // namespace splitter
