#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

struct SDL_Window;
union SDL_Event;

namespace splitter {

class Profiler;

/// Settings for an Application. Plain data so it can later be loaded from a
/// config file or overridden from the command line.
struct AppConfig {
    std::string title = "Splitter";
    int width = 1280;
    int height = 720;

    /// Run without creating a window. Used by CI, tests, and tooling.
    bool headless = false;

    /// Stop after this many frames. Unset means run until the user quits.
    std::optional<std::uint64_t> maxFrames;

    /// Save the last frame (or frame 60 without maxFrames) to this PNG file.
    /// Lets people, tools, and coding assistants check what a game looks like.
    std::string screenshotPath;

    /// Measure where the time goes from the start, show it on screen, and log
    /// a table of the last frames at the end (see core/Profiler.hpp).
    bool profile = false;

    /// Language to start in ("fr"), rather than the player's own (see Game::saveLanguage).
    std::string language;

    /// How much work 3D pictures may be: "high", "medium", or "low" (see render/Quality3D.hpp).
    /// Empty for what the game's settings say.
    std::string quality;

    /// Try a game's touch controls on a computer: they show, and the mouse is a finger.
    bool touch = false;

    /// Length of one simulation step in seconds. Game logic that must be
    /// deterministic (physics, RTS lockstep, platformer movement) runs in
    /// onFixedUpdate at exactly this rate, independent of the frame rate.
    double fixedTimestep = 1.0 / 60.0;

    /// Upper bound on simulation steps per frame, so a long stall (debugger,
    /// window drag) cannot trigger a "spiral of death". Excess time is dropped.
    int maxFixedStepsPerFrame = 8;
};

/// Parses common engine flags (--headless, --frames N, --screenshot FILE, --profile,
/// --language CODE, --quality NAME, --touch) into `config`.
/// Unknown arguments are ignored so games can add their own.
void parseCommandLine(int argc, char** argv, AppConfig& config);

/// Owns the platform layer and the main loop. Games derive from this and
/// override the hooks they need.
class Application {
public:
    explicit Application(AppConfig config);
    virtual ~Application();

    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    /// Runs the main loop. Returns a process exit code. Programs should call
    /// splitter::runApp from main() instead, so they also work in a browser.
    int run();

    // --- Driving the loop yourself -------------------------------------------
    // For programs that already have a main loop, or none: an older game that waits for a key
    // deep inside a menu, a tool that draws only when something changed. Call start(), then
    // frame() whenever there is something new to show and pumpEvents() to wait for the player,
    // and finish() at the end. Not in a browser or on iOS, which call the game instead.

    /// Opens the window and starts the game. False, after logging why, if it cannot.
    bool start();
    /// Handles events, advances the game by the time since the last frame, and draws. Waits for
    /// the screen, if the game follows its rate. False once something asked to quit.
    bool frame();
    /// Handles the events that are there, without a frame. If there are none, waits for one for
    /// up to `waitSeconds` (below zero: for as long as it takes) without using the processor.
    /// True if there were any.
    bool pumpEvents(double waitSeconds = 0.0);
    /// Ends the game and closes the window. Returns a process exit code.
    int finish();

    /// Asks the loop to stop at the end of the current frame.
    void requestQuit() { m_quitRequested = true; }

    [[nodiscard]] const AppConfig& config() const { return m_config; }
    [[nodiscard]] std::uint64_t frameCount() const { return m_frameCount; }
    [[nodiscard]] std::uint64_t fixedStepCount() const { return m_fixedStepCount; }

    /// How far the current frame sits between the last two fixed steps, in
    /// [0, 1). Renderers use it to interpolate simulation state smoothly.
    [[nodiscard]] double fixedAlpha() const { return m_fixedAlpha; }

    /// The main window, or nullptr when headless. Opaque to game code; engine
    /// modules (renderer, input) use it to attach to the platform layer.
    [[nodiscard]] SDL_Window* window() const { return m_window; }

    /// Advances the loop by `deltaSeconds`: runs zero or more fixed steps,
    /// then one variable update. run() calls this with wall-clock time (or,
    /// when headless, with exactly one fixed step so runs are reproducible).
    /// Public so tests and tools can drive the loop with any time sequence.
    void tick(double deltaSeconds);

protected:
    /// Called once after the platform layer is ready. Return false to abort.
    virtual bool onStart() { return true; }

    /// Called zero or more times per frame, each time with fixedTimestep.
    /// Put simulation here.
    virtual void onFixedUpdate(double /*stepSeconds*/) {}

    /// Called once per frame, after any fixed steps, with the elapsed time in
    /// seconds. Put presentation here: cameras, animation blending, UI.
    virtual void onUpdate(double /*deltaSeconds*/) {}

    /// Called once before the platform layer shuts down.
    virtual void onShutdown() {}

    /// The player closed the window, or the system wants the app to end. Return false to go on,
    /// for example to ask about unsaved work first and then call requestQuit().
    virtual bool onQuitRequested() { return true; }

    /// Called several times a second while pumpEvents() waits, for what must go on without
    /// frames. The runtime keeps streamed music supplied here.
    virtual void onWaiting() {}

    /// Where pumpEvents() reports the time it sleeps, so that a program waiting for its
    /// player doesn't look busy. The runtime returns the game's profiler.
    virtual Profiler* waitProfiler() { return nullptr; }

    /// Called for every platform event before the loop handles quit requests.
    /// The runtime uses it to feed input; most games never override it.
    virtual void onPlatformEvent(const SDL_Event& /*event*/) {}

    /// Called when a phone puts the app in the background, before it stops running, and when it
    /// is back. The system may end an app in the background without another word, so this is the
    /// time to keep what should not be lost. No time passes for the game in between.
    virtual void onSuspend() {}
    virtual void onResume() {}

    /// Tell the loop that something else (a vsync'd renderer) paces frames,
    /// so it stops sleeping between frames.
    void setFramesPacedExternally(bool paced) { m_framesPacedExternally = paced; }

private:
    bool initPlatform();
    void shutdownPlatform();

    AppConfig m_config;
    SDL_Window* m_window = nullptr;
    bool m_platformReady = false;
    bool m_quitRequested = false;
    /// SDL does not queue the events for leaving and coming back. It only shows them to a
    /// watcher, from inside pumpEvents(), because the app may stop right afterwards.
    static bool watchEvent(void* app, SDL_Event* event);

    bool m_suspended = false;
    bool m_framesPacedExternally = false;
    std::uint64_t m_previousCounter = 0;
    std::uint64_t m_frameCount = 0;
    std::uint64_t m_fixedStepCount = 0;
    double m_fixedAccumulator = 0.0;
    double m_fixedAlpha = 0.0;
};

/// Runs `app` and returns its exit code; the way main() should start a game.
/// In a browser (Emscripten, windowed) the page drives the frames after main()
/// has returned, so runApp hands the app to the page instead of destroying it,
/// and the app shuts down when it quits. Do no work after calling it.
int runApp(std::unique_ptr<Application> app);

} // namespace splitter
