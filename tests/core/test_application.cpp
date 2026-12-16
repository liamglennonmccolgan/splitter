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
    int updates = 0;
    int shutdowns = 0;

protected:
    bool onStart() override { ++starts; return true; }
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
}
