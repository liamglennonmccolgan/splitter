#include "splitter/core/Application.hpp"

#include "platform/Phone.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/core/Profiler.hpp"

#include <SDL3/SDL.h>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <string_view>
#include <utility>

namespace splitter {

void parseCommandLine(int argc, char** argv, AppConfig& config) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--headless") {
            config.headless = true;
        } else if (arg == "--profile") {
            config.profile = true;
        } else if (arg == "--touch") {
            config.touch = true;
        } else if (arg == "--screenshot" && i + 1 < argc) {
            config.screenshotPath = argv[++i];
        } else if (arg == "--language" && i + 1 < argc) {
            config.language = argv[++i];
        } else if (arg == "--quality" && i + 1 < argc) {
            config.quality = argv[++i];
        } else if (arg == "--frames" && i + 1 < argc) {
            const std::string_view value = argv[++i];
            std::uint64_t frames = 0;
            const auto [ptr, ec] =
                std::from_chars(value.data(), value.data() + value.size(), frames);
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
    const SDL_InitFlags flags =
        m_config.headless ? SDL_INIT_EVENTS : (SDL_INIT_VIDEO | SDL_INIT_GAMEPAD);
    // Android's Back button is a key like Escape, rather than closing the app at once.
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
    // The game follows fingers itself (ui/TouchControls.hpp); a mouse is one only when asked to.
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, m_config.touch ? "1" : "0");
    // On iOS, sound mixes with the player's own music and follows the silent switch, as games do.
    // SDL would otherwise turn that music down.
    SDL_SetHintWithPriority(SDL_HINT_AUDIO_CATEGORY, "ambient", SDL_HINT_DEFAULT);
    if (!SDL_Init(flags)) {
        log::error("SDL_Init failed: {}", SDL_GetError());
        return false;
    }
    m_platformReady = true;
    SDL_AddEventWatch(watchEvent, this);

    if (!m_config.headless) {
        SDL_WindowFlags windowFlags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
#ifdef __EMSCRIPTEN__
        // In a browser the game fills the page and follows its size.
        windowFlags |= SDL_WINDOW_FILL_DOCUMENT;
        // WebGL 2, for 2D shaders. Left to itself, SDL's renderer asks for WebGL 1.
        windowFlags |= SDL_WINDOW_OPENGL;
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
#endif
        if (detail::kPhone) {
            // Without the status and navigation bars. On iOS, swiping up from the edge takes two
            // tries, so that a thumb at the bottom of the screen does not leave the game.
            windowFlags |= SDL_WINDOW_FULLSCREEN;
        }
        m_window =
            SDL_CreateWindow(m_config.title.c_str(), m_config.width, m_config.height, windowFlags);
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
    if (m_platformReady) {
        SDL_RemoveEventWatch(watchEvent, this);
    }
    if (m_window != nullptr) {
        SDL_DestroyWindow(m_window);
        m_window = nullptr;
    }
    if (m_platformReady) {
        SDL_Quit();
        m_platformReady = false;
    }
}

bool Application::watchEvent(void* app, SDL_Event* event) {
    auto& self = *static_cast<Application*>(app);
    if (event->type == SDL_EVENT_WILL_ENTER_BACKGROUND && !self.m_suspended) {
        self.m_suspended = true;
        log::info("Paused after {} frames: the app is in the background", self.m_frameCount);
        self.onSuspend();
    } else if (event->type == SDL_EVENT_DID_ENTER_FOREGROUND && self.m_suspended) {
        self.m_suspended = false;
        self.m_previousCounter = SDL_GetPerformanceCounter();
        log::info("Resumed");
        self.onResume();
    }
    return true;
}

bool Application::pumpEvents(double waitSeconds) {
    SDL_Event event;
    bool more = false;
    if (waitSeconds != 0.0) {
        constexpr Uint64 kSlice = 100; // milliseconds between calls of onWaiting()
        const Uint64 start = SDL_GetTicks();
        const auto limit =
            waitSeconds < 0.0
                ? UINT64_MAX
                : static_cast<Uint64>(std::min(std::ceil(waitSeconds * 1000.0), 1e15));
        std::optional<Profiler::Use> profiling;
        if (Profiler* profiler = waitProfiler()) {
            profiling.emplace(*profiler);
        }
        while (!more) {
            const Uint64 waited = SDL_GetTicks() - start;
            if (waited >= limit) {
                break;
            }
            onWaiting();
            const ProfileScope scope("Wait for events", true);
            more =
                SDL_WaitEventTimeout(&event, static_cast<Sint32>(std::min(kSlice, limit - waited)));
        }
    }
    if (!more) {
        more = SDL_PollEvent(&event);
    }
    const bool any = more;
    for (; more; more = SDL_PollEvent(&event)) {
        onPlatformEvent(event);
        if (event.type == SDL_EVENT_QUIT) {
            // Logged because on a phone the system, not the player, often asks.
            log::info("Quit requested by the platform");
            if (onQuitRequested()) {
                requestQuit();
            }
        }
    }
    return any;
}

void Application::tick(double deltaSeconds) {
    const double step = m_config.fixedTimestep;
    m_fixedAccumulator += deltaSeconds;

    int steps = 0;
    while (m_fixedAccumulator >= step && steps < m_config.maxFixedStepsPerFrame) {
        onFixedUpdate(step);
        m_fixedAccumulator -= step;
        ++m_fixedStepCount;
        ++steps;
    }
    if (m_fixedAccumulator >= step) {
        // Hit the per-frame cap: drop the backlog instead of falling further behind.
        m_fixedAccumulator = 0.0;
    }
    m_fixedAlpha = m_fixedAccumulator / step;

    onUpdate(deltaSeconds);
    ++m_frameCount;
}

bool Application::start() {
    if (!(m_config.fixedTimestep > 0.0) || m_config.maxFixedStepsPerFrame < 1) {
        log::error("Invalid AppConfig: fixedTimestep must be > 0 and maxFixedStepsPerFrame >= 1");
        return false;
    }
    if (!initPlatform() || !onStart()) {
        shutdownPlatform();
        return false;
    }
    m_previousCounter = SDL_GetPerformanceCounter();
    return true;
}

int Application::run() {
    if (!start()) {
        return 1;
    }

#ifdef __EMSCRIPTEN__
    if (!m_config.headless) {
        // A browser tab must hand control back to the page after every frame,
        // so the browser calls runFrame from requestAnimationFrame instead.
        // This call does not return: it unwinds the stack back to the page,
        // which is why games start through runApp and live on the heap.
        // finish() runs when the game asks to quit.
        emscripten_set_main_loop_arg(
            [](void* self) {
                auto* app = static_cast<Application*>(self);
                if (!app->frame()) {
                    emscripten_cancel_main_loop();
                    app->finish();
                }
            },
            this, 0, true);
    }
#endif

#ifdef SDL_PLATFORM_IOS
    if (!m_config.headless) {
        // The screen calls for each frame when it is ready for one, up to 120 times a second,
        // and UIKit runs in between. As in a browser, main() returns first (see runApp).
        const auto frame = [](void* self) {
            auto* app = static_cast<Application*>(self);
            if (!app->frame()) {
                std::exit(app->finish()); // iOS has no other way for an app to end itself
            }
        };
        if (!SDL_SetiOSAnimationCallback(m_window, 1, frame, this)) {
            log::error("Cannot follow the screen: {}", SDL_GetError());
            return 1;
        }
        return 0;
    }
#endif

    while (frame()) {
        if (!m_config.headless && !m_framesPacedExternally) {
            // Nothing presents with vsync, so yield instead of spinning a core at 100%.
            SDL_Delay(1);
        }
    }
    return finish();
}

bool Application::frame() {
    pumpEvents();
    if (m_suspended && !m_quitRequested) {
        // There is nothing to draw on. SDL makes the next pumpEvents() wait on Android; elsewhere
        // this keeps the loop from spinning.
        SDL_Delay(10);
        return true;
    }

    const std::uint64_t now = SDL_GetPerformanceCounter();
    const double wallDelta = static_cast<double>(now - m_previousCounter) /
                             static_cast<double>(SDL_GetPerformanceFrequency());
    m_previousCounter = now;

    // Headless runs use simulated time, one fixed step per frame, so tests
    // and tools get identical results on every machine.
    tick(m_config.headless ? m_config.fixedTimestep : wallDelta);

    if (m_config.maxFrames && m_frameCount >= *m_config.maxFrames) {
        requestQuit();
    }
    return !m_quitRequested;
}

int Application::finish() {
    onShutdown();
    log::info("Shut down after {} frames", m_frameCount);
    shutdownPlatform();
    return 0;
}

int runApp(std::unique_ptr<Application> app) {
    if (!app) {
        return 1;
    }
#ifdef __EMSCRIPTEN__
    // The page owns the app from here: leaving main() unwinds the stack.
    return app.release()->run();
#elif defined(SDL_PLATFORM_IOS)
    // Frames go on after main() has returned, so the app stays. A run that is over by now has
    // failed or had no window; without the exit, iOS would keep showing an empty screen.
    const bool windowed = !app->config().headless;
    const int result = app.release()->run();
    if (result != 0 || !windowed) {
        std::exit(result);
    }
    return result;
#else
    return app->run();
#endif
}

} // namespace splitter
