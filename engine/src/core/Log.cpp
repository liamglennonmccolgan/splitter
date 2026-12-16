#include "splitter/core/Log.hpp"

#include <cstdio>

namespace splitter::log {

namespace {
const char* prefix(Level level) {
    switch (level) {
        case Level::Trace: return "trace";
        case Level::Info:  return "info ";
        case Level::Warn:  return "warn ";
        case Level::Error: return "error";
    }
    return "?????";
}
} // namespace

void write(Level level, std::string_view message) {
    std::fprintf(stderr, "[splitter %s] %.*s\n", prefix(level),
                 static_cast<int>(message.size()), message.data());
}

} // namespace splitter::log
