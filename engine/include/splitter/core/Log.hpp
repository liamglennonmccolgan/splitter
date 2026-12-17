#pragma once

#include <format>
#include <functional>
#include <string_view>
#include <utility>

namespace splitter::log {

enum class Level { Trace, Info, Warn, Error };

/// Writes one already-formatted line to stderr with a level prefix, and
/// passes it to the listener, if one is set.
void write(Level level, std::string_view message);

/// Receives every log line in addition to stderr (the editor's console uses
/// it). May be called from any thread. Pass an empty function to remove it.
using Listener = std::function<void(Level level, std::string_view message)>;
void setListener(Listener listener);

template <typename... Args> void info(std::format_string<Args...> fmt, Args&&... args) {
    write(Level::Info, std::format(fmt, std::forward<Args>(args)...));
}

template <typename... Args> void warn(std::format_string<Args...> fmt, Args&&... args) {
    write(Level::Warn, std::format(fmt, std::forward<Args>(args)...));
}

template <typename... Args> void error(std::format_string<Args...> fmt, Args&&... args) {
    write(Level::Error, std::format(fmt, std::forward<Args>(args)...));
}

} // namespace splitter::log
