#include <splitter/core/Application.hpp>

#include <doctest/doctest.h>

#include <array>

using splitter::AppConfig;
using splitter::Application;

TEST_CASE("parseCommandLine reads engine flags") {
    std::array<char*, 4> argv{const_cast<char*>("app"), const_cast<char*>("--headless"),
                              const_cast<char*>("--frames"), const_cast<char*>("42")};
    AppConfig config;
    splitter::parseCommandLine(static_cast<int>(argv.size()), argv.data(), config);

    CHECK(config.headless);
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
    bool onStart() override { ++starts; return true; }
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

TEST_CASE("run rejects an invalid fixed timestep") {
    AppConfig config;
    config.headless = true;
    config.maxFrames = 1;
    config.fixedTimestep = 0.0;

    CountingApp app(config);
    CHECK(app.run() == 1);
    CHECK(app.starts == 0);
}
