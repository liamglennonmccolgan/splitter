#include "splitter/core/Log.hpp"

#include <cstdio>
#ifdef __ANDROID__
#include <android/log.h>
#endif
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

#ifndef __ANDROID__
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
#endif
} // namespace

void write(Level level, std::string_view message) {
#ifdef __ANDROID__
    // Android discards stderr; logcat shows these under the tag "splitter".
    const int priority = level == Level::Error  ? ANDROID_LOG_ERROR
                         : level == Level::Warn ? ANDROID_LOG_WARN
                         : level == Level::Info ? ANDROID_LOG_INFO
                                                : ANDROID_LOG_VERBOSE;
    __android_log_print(priority, "splitter", "%.*s", static_cast<int>(message.size()),
                        message.data());
#else
    std::fprintf(stderr, "[splitter %s] %.*s\n", prefix(level), static_cast<int>(message.size()),
                 message.data());
#endif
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
