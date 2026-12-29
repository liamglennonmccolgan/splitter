#include <splitter/core/Application.hpp>
#include <splitter/core/Profiler.hpp>

#include <SDL3/SDL.h>
#include <doctest/doctest.h>

#include <array>
#include <memory>
#include <utility>

using splitter::AppConfig;
using splitter::Application;
using splitter::Profiler;
using splitter::ProfileReport;

TEST_CASE("parseCommandLine reads engine flags") {
    std::array<char*, 5> argv{const_cast<char*>("app"), const_cast<char*>("--headless"),
                              const_cast<char*>("--touch"), const_cast<char*>("--frames"),
                              const_cast<char*>("42")};
    AppConfig config;
    splitter::parseCommandLine(static_cast<int>(argv.size()), argv.data(), config);

    CHECK(config.headless);
    CHECK(config.touch);
    REQUIRE(config.maxFrames.has_value());
    CHECK(*config.maxFrames == 42);
}

TEST_CASE("parseCommandLine ignores bad and unknown arguments") {
    std::array<char*, 4> argv{const_cast<char*>("app"), const_cast<char*>("--level=3"),
                              const_cast<char*>("--frames"), const_cast<char*>("abc")};
    AppConfig config;
    splitter::parseCommandLine(static_cast<int>(argv.size()), argv.data(), config);

    CHECK_FALSE(config.headless);
    CHECK_FALSE(config.maxFrames.has_value());
}

namespace {
class CountingApp final : public Application {
public:
    using Application::Application;
    int starts = 0;
    int fixedUpdates = 0;
    int updates = 0;
    int shutdowns = 0;

protected:
    bool onStart() override {
        ++starts;
        return true;
    }
    void onFixedUpdate(double) override { ++fixedUpdates; }
    void onUpdate(double) override { ++updates; }
    void onShutdown() override { ++shutdowns; }
};
} // namespace

TEST_CASE("headless Application runs the requested number of frames") {
    AppConfig config;
    config.headless = true;
    config.maxFrames = 10;

    CountingApp app(config);
    CHECK(app.run() == 0);
    CHECK(app.starts == 1);
    CHECK(app.updates == 10);
    CHECK(app.shutdowns == 1);
    CHECK(app.frameCount() == 10);
    // Headless runs use simulated time: exactly one fixed step per frame.
    CHECK(app.fixedUpdates == 10);
}

TEST_CASE("tick runs fixed steps at the configured rate regardless of frame time") {
    AppConfig config;
    config.fixedTimestep = 0.25;

    CountingApp app(config);

    // Half a step: no simulation yet, halfway to the next step.
    app.tick(0.125);
    CHECK(app.fixedUpdates == 0);
    CHECK(app.updates == 1);
    CHECK(app.fixedAlpha() == doctest::Approx(0.5));

    // Another 0.75 s brings the total to 0.875 s: three steps, 0.125 s left over.
    app.tick(0.75);
    CHECK(app.fixedUpdates == 3);
    CHECK(app.updates == 2);
    CHECK(app.fixedAlpha() == doctest::Approx(0.5));
    CHECK(app.fixedStepCount() == 3);
}

TEST_CASE("tick caps fixed steps per frame and drops the backlog") {
    AppConfig config;
    config.fixedTimestep = 0.1;
    config.maxFixedStepsPerFrame = 4;

    CountingApp app(config);
    app.tick(10.0); // a long stall, e.g. a breakpoint
    CHECK(app.fixedUpdates == 4);
    CHECK(app.fixedAlpha() == doctest::Approx(0.0));

    app.tick(0.1);
    CHECK(app.fixedUpdates == 5);
}

TEST_CASE("a program can drive the frames itself, and wait for events in between") {
    AppConfig config;
    config.headless = true;
    CountingApp app(config);
    REQUIRE(app.start());
    CHECK(app.starts == 1);
    CHECK(app.frame());
    CHECK(app.frame());
    CHECK(app.updates == 2);

    while (app.pumpEvents()) {
    }
    CHECK_FALSE(app.pumpEvents(0.001)); // gives up when nothing comes
    SDL_Event event{};
    event.type = SDL_EVENT_USER;
    SDL_PushEvent(&event);
    CHECK(app.pumpEvents(-1.0));
    CHECK(app.updates == 2); // waiting draws nothing

    app.requestQuit();
    CHECK_FALSE(app.frame());
    CHECK(app.finish() == 0);
    CHECK(app.shutdowns == 1);
}

namespace {
/// Has unsaved work the first time somebody closes it.
class StubbornApp final : public Application {
public:
    using Application::Application;
    int asked = 0;

protected:
    bool onQuitRequested() override { return ++asked > 1; }
};
} // namespace

TEST_CASE("work goes on while a program waits") {
    class Waiting final : public Application {
    public:
        using Application::Application;
        int slices = 0;

    protected:
        void onWaiting() override { ++slices; }
    };
    AppConfig config;
    config.headless = true;
    Waiting app(config);
    REQUIRE(app.start());
    while (app.pumpEvents()) {
    }
    CHECK(app.slices == 0);
    CHECK_FALSE(app.pumpEvents(0.25));
    CHECK(app.slices >= 2);
    app.finish();
}

TEST_CASE("waiting for events is not measured as work") {
    class Measured final : public Application {
    public:
        using Application::Application;
        Profiler profiler;

    protected:
        Profiler* waitProfiler() override { return &profiler; }
    };
    AppConfig config;
    config.headless = true;
    Measured app(config);
    REQUIRE(app.start());
    while (app.pumpEvents()) {
    }
    app.profiler.setEnabled(true);
    app.profiler.nextFrame();
    CHECK_FALSE(app.pumpEvents(0.2));
    app.profiler.nextFrame();
    const ProfileReport report = app.profiler.report();
    CHECK(report.frameMs >= 190.0);
    CHECK(report.cpuMs < report.frameMs / 2.0);
    CHECK(Profiler::current() == nullptr);
    app.finish();
}

TEST_CASE("a game may refuse to quit") {
    AppConfig config;
    config.headless = true;
    StubbornApp app(config);
    REQUIRE(app.start());
    SDL_Event event{};
    event.type = SDL_EVENT_QUIT;
    SDL_PushEvent(&event);
    CHECK(app.frame());
    SDL_PushEvent(&event);
    CHECK_FALSE(app.frame());
    CHECK(app.asked == 2);
    app.finish();
}

TEST_CASE("run rejects an invalid fixed timestep") {
    AppConfig config;
    config.headless = true;
    config.maxFrames = 1;
    config.fixedTimestep = 0.0;

    CountingApp app(config);
    CHECK(app.run() == 1);
    CHECK(app.starts == 0);
}

namespace {
/// Records its frames and destruction outside itself, since runApp owns it.
class ReportingApp final : public Application {
public:
    ReportingApp(AppConfig config, int& frames, bool& destroyed)
        : Application(std::move(config)), m_frames(frames), m_destroyed(destroyed) {}
    ~ReportingApp() override { m_destroyed = true; }
    ReportingApp(const ReportingApp&) = delete;
    ReportingApp& operator=(const ReportingApp&) = delete;

protected:
    void onUpdate(double) override { ++m_frames; }

private:
    int& m_frames;
    bool& m_destroyed;
};
} // namespace

TEST_CASE("runApp runs an app and returns its exit code") {
    AppConfig config;
    config.headless = true;
    config.maxFrames = 5;
    int frames = 0;
    bool destroyed = false;

    CHECK(splitter::runApp(std::make_unique<ReportingApp>(config, frames, destroyed)) == 0);
    CHECK(frames == 5);
#ifdef __EMSCRIPTEN__
    CHECK_FALSE(destroyed); // the page owns the app in a browser
#else
    CHECK(destroyed);
#endif
    CHECK(splitter::runApp(nullptr) == 1);
}

#ifndef __EMSCRIPTEN__ // its timer needs a thread, and browsers pause pages themselves
namespace {
/// Goes to the background after its third frame, as a phone app does when Home is pressed.
class PhoneApp final : public Application {
public:
    using Application::Application;
    int updates = 0;
    int suspends = 0;
    int resumes = 0;
    int updatesWhileAway = 0;

protected:
    bool onStart() override { return true; }
    void onFixedUpdate(double) override {}
    void onUpdate(double) override {
        updatesWhileAway += suspends > resumes ? 1 : 0;
        if (++updates == 3) {
            send(SDL_EVENT_WILL_ENTER_BACKGROUND);
            send(SDL_EVENT_DID_ENTER_BACKGROUND);
        }
    }
    void onSuspend() override {
        ++suspends;
        // Back again a few turns of the loop later.
        SDL_AddTimer(
            50,
            [](void*, SDL_TimerID, Uint32) -> Uint32 {
                send(SDL_EVENT_USER);
                return 0;
            },
            nullptr);
    }
    void onPlatformEvent(const SDL_Event& event) override {
        if (event.type == SDL_EVENT_USER) {
            send(SDL_EVENT_DID_ENTER_FOREGROUND);
        }
    }
    void onResume() override { ++resumes; }

private:
    static void send(Uint32 type) {
        SDL_Event event{};
        event.type = type;
        SDL_PushEvent(&event);
    }
};
} // namespace

TEST_CASE("an application in the background stops updating until it is back") {
    AppConfig config;
    config.headless = true;
    config.maxFrames = 6;
    PhoneApp app(config);
    CHECK(app.run() == 0);
    CHECK(app.suspends == 1);
    CHECK(app.resumes == 1);
    CHECK(app.updates == 6);
    CHECK(app.updatesWhileAway == 0);
}
#endif
