#pragma once

#include <cstdint>
#include <optional>
#include <string>

struct SDL_Window;

namespace splitter {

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
};

/// Parses common engine flags (--headless, --frames N) into `config`.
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

    /// Runs the main loop. Returns a process exit code.
    int run();

    /// Asks the loop to stop at the end of the current frame.
    void requestQuit() { m_quitRequested = true; }

    [[nodiscard]] const AppConfig& config() const { return m_config; }
    [[nodiscard]] std::uint64_t frameCount() const { return m_frameCount; }

protected:
    /// Called once after the platform layer is ready. Return false to abort.
    virtual bool onStart() { return true; }

    /// Called once per frame with the elapsed time in seconds.
    virtual void onUpdate(double /*deltaSeconds*/) {}

    /// Called once before the platform layer shuts down.
    virtual void onShutdown() {}

private:
    bool initPlatform();
    void shutdownPlatform();
    void pumpEvents();

    AppConfig m_config;
    SDL_Window* m_window = nullptr;
    bool m_platformReady = false;
    bool m_quitRequested = false;
    std::uint64_t m_frameCount = 0;
};

} // namespace splitter
