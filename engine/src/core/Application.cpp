#include "splitter/core/Application.hpp"

#include "splitter/core/Log.hpp"

#include <SDL3/SDL.h>

#include <charconv>
#include <string_view>
#include <utility>

namespace splitter {

void parseCommandLine(int argc, char** argv, AppConfig& config) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--headless") {
            config.headless = true;
        } else if (arg == "--frames" && i + 1 < argc) {
            const std::string_view value = argv[++i];
            std::uint64_t frames = 0;
            const auto [ptr, ec] = std::from_chars(value.data(), value.data() + value.size(), frames);
            if (ec == std::errc{} && ptr == value.data() + value.size()) {
                config.maxFrames = frames;
            } else {
                log::warn("Ignoring invalid --frames value '{}'", value);
            }
        }
    }
}

Application::Application(AppConfig config) : m_config(std::move(config)) {}

Application::~Application() {
    shutdownPlatform();
}

bool Application::initPlatform() {
    const SDL_InitFlags flags = m_config.headless ? SDL_INIT_EVENTS : SDL_INIT_VIDEO;
    if (!SDL_Init(flags)) {
        log::error("SDL_Init failed: {}", SDL_GetError());
        return false;
    }
    m_platformReady = true;

    if (!m_config.headless) {
        m_window = SDL_CreateWindow(m_config.title.c_str(), m_config.width, m_config.height,
                                    SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
        if (m_window == nullptr) {
            log::error("SDL_CreateWindow failed: {}", SDL_GetError());
            return false;
        }
    }

    log::info("Platform ready (SDL {}.{}.{}, {})", SDL_MAJOR_VERSION, SDL_MINOR_VERSION,
              SDL_MICRO_VERSION, m_config.headless ? "headless" : "windowed");
    return true;
}

void Application::shutdownPlatform() {
    if (m_window != nullptr) {
        SDL_DestroyWindow(m_window);
        m_window = nullptr;
    }
    if (m_platformReady) {
        SDL_Quit();
        m_platformReady = false;
    }
}

void Application::pumpEvents() {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_EVENT_QUIT) {
            requestQuit();
        }
    }
}

int Application::run() {
    if (!initPlatform() || !onStart()) {
        shutdownPlatform();
        return 1;
    }

    std::uint64_t previous = SDL_GetPerformanceCounter();
    const auto frequency = static_cast<double>(SDL_GetPerformanceFrequency());

    while (!m_quitRequested) {
        pumpEvents();

        const std::uint64_t now = SDL_GetPerformanceCounter();
        const double deltaSeconds = static_cast<double>(now - previous) / frequency;
        previous = now;

        onUpdate(deltaSeconds);
        ++m_frameCount;

        if (m_config.maxFrames && m_frameCount >= *m_config.maxFrames) {
            requestQuit();
        }
    }

    onShutdown();
    log::info("Shut down after {} frames", m_frameCount);
    shutdownPlatform();
    return 0;
}

} // namespace splitter
