#include "splitter/core/Log.hpp"

#include <cstdio>
#include <mutex>
#include <utility>

namespace splitter::log {

namespace {
std::mutex& listenerMutex() {
    static std::mutex mutex;
    return mutex;
}
Listener& listener() {
    static Listener instance;
    return instance;
}

const char* prefix(Level level) {
    switch (level) {
    case Level::Trace:
        return "trace";
    case Level::Info:
        return "info ";
    case Level::Warn:
        return "warn ";
    case Level::Error:
        return "error";
    }
    return "?????";
}
} // namespace

void write(Level level, std::string_view message) {
    std::fprintf(stderr, "[splitter %s] %.*s\n", prefix(level), static_cast<int>(message.size()),
                 message.data());
    const std::lock_guard lock(listenerMutex());
    if (listener()) {
        listener()(level, message);
    }
}

void setListener(Listener newListener) {
    const std::lock_guard lock(listenerMutex());
    listener() = std::move(newListener);
}

} // namespace splitter::log
