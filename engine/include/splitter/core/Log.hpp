#pragma once

#include <format>
#include <string_view>
#include <utility>

namespace splitter::log {

enum class Level { Trace, Info, Warn, Error };

/// Writes one already-formatted line to stderr with a level prefix.
void write(Level level, std::string_view message);

template <typename... Args>
void info(std::format_string<Args...> fmt, Args&&... args) {
    write(Level::Info, std::format(fmt, std::forward<Args>(args)...));
}

template <typename... Args>
void warn(std::format_string<Args...> fmt, Args&&... args) {
    write(Level::Warn, std::format(fmt, std::forward<Args>(args)...));
}

template <typename... Args>
void error(std::format_string<Args...> fmt, Args&&... args) {
    write(Level::Error, std::format(fmt, std::forward<Args>(args)...));
}

} // namespace splitter::log
