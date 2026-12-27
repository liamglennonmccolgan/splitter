#pragma once
// Private to the render module.

#include <string>
#include <string_view>

namespace splitter {

/// SDL_ttf lays a line of Hebrew or Arabic out from right to left as a whole, so the numbers and
/// Latin words in it would come out backwards. This returns the text with those turned around, so
/// that they read properly once laid out. Lines whose first letter is written from left to right
/// come back as they are.
///
/// It covers the cases that game texts have, not all of Unicode's bidirectional algorithm: a
/// Hebrew word within an English line, or a wrap inside a Latin phrase, is not handled.
std::string prepareRightToLeft(std::string_view text);

} // namespace splitter
