// The profiler in a running game: its key, its Lua module, what it draws, and
// that measuring the GPU does not change the picture.
#include "TestUtil.hpp"

#include <splitter/render/Renderer2D.hpp>
#include <splitter/render/Renderer3D.hpp>
#include <splitter/runtime/Game.hpp>

#include <SDL3/SDL.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <cstdlib>
#include <string>
#include <vector>

using namespace splitter;

namespace {

constexpr const char* kScene = R"({"entities": [
  {"name": "camera", "Transform2D": {}, "Camera2D": {}},
  {"name": "busy", "Transform2D": {}, "Script": {"path": "scripts/busy.lua"}}
]})";

constexpr const char* kBusy = R"(
local M = {}
function M:update(dt)
    profiler.begin("Counting")
    local n = 0
    for i = 1, 1000 do n = n + i end
    profiler.finish()
    local stats = profiler.stats()
    if stats then
        for _, row in ipairs(stats.cpu) do
            if row.name == "Counting" then found = true end
        end
    end
end
return M
)";

class Harness : public Game {
public:
    using Game::Game;
    using Game::onPlatformEvent;
    using Game::onShutdown;
    using Game::onStart;
    void press(SDL_Scancode code) {
        SDL_Event event{};
        event.type = SDL_EVENT_KEY_DOWN;
        event.key.scancode = code;
        event.key.down = true;
        onPlatformEvent(event);
        event.type = SDL_EVENT_KEY_UP;
        event.key.down = false;
        onPlatformEvent(event);
    }
    void finger(SDL_EventType type, SDL_FingerID id) {
        SDL_Event event{};
        event.type = type;
        event.tfinger.fingerID = id;
        onPlatformEvent(event);
    }
    void frames(int count) {
        for (int i = 0; i < count; ++i) {
            tick(1.0 / 60.0);
        }
    }
};

const ProfileRow* find(const std::vector<ProfileRow>& rows, const std::string& name) {
    const auto it = std::ranges::find(rows, name, &ProfileRow::name);
    return it == rows.end() ? nullptr : &*it;
}

AppConfig headless(const GameSettings& settings) {
    AppConfig config = settings.appConfig();
    config.headless = true;
    return config;
}

void compareTimedPicture() {
    Renderer3D renderer;
    if (!renderer.initOffscreen(160, 120)) {
        MESSAGE("skipped: no GPU device");
        return;
    }
    const Mesh box = renderer.createMesh(primitives::box());
    const Mesh floor = renderer.createMesh(primitives::plane());
    const auto draw = [&] {
        View3D view;
        view.eye = {3.0f, 3.0f, 4.0f};
        view.view = Mat4::lookAt(view.eye, {});
        view.projection = Mat4::perspective(degreesToRadians(60.0f), 160.0f / 120.0f, 0.1f, 100.0f);
        renderer.beginFrame(view);
        SunLight sun;
        sun.direction = {-0.4f, -1.0f, -0.3f};
        sun.shadows = true;
        renderer.setSun(sun);
        LocalLight3D lamp;
        lamp.position = {0.0f, 2.0f, 1.5f};
        lamp.color = {1.0f, 0.4f, 0.1f};
        lamp.shadows = true;
        renderer.addLight(lamp);
        renderer.draw(floor,
                      Mat4::translation({0.0f, -0.5f, 0.0f}) * Mat4::scaling({8.0f, 1.0f, 8.0f}));
        renderer.draw(box, Mat4::identity());
        Material3D water;
        water.liquid = Liquid3D{};
        renderer.draw(floor,
                      Mat4::translation({0.0f, -0.2f, 0.0f}) * Mat4::scaling({4.0f, 1.0f, 4.0f}),
                      water);
        ParticleBatch3D sparks;
        sparks.particles.push_back({});
        sparks.particles.back().position = {1.0f, 1.0f, 0.0f};
        sparks.particles.back().size = 0.5f;
        renderer.drawParticles(sparks);
        renderer.endFrame();
        renderer.render();
    };
    draw();
    const auto plain = renderer.readPixels();
    REQUIRE(plain);
    CHECK(renderer.takeGpuTimes(true).empty());

    renderer.setGpuTiming(true);
    draw();
    draw();
    const auto frames = renderer.takeGpuTimes(true);
    const auto timed = renderer.readPixels();
    REQUIRE(timed);
    CHECK(std::ranges::equal(plain->rgba, timed->rgba,
                             [](int a, int b) { return std::abs(a - b) <= 1; }));
    REQUIRE(frames.size() == 2);
    std::vector<std::string> names;
    double total = 0.0;
    for (const GpuPassTime& pass : frames[1]) {
        names.push_back(pass.name);
        CHECK(pass.ms >= 0.0);
        total += pass.ms;
    }
    CHECK(names == std::vector<std::string>{"Uploads", "Sun shadows", "Point and spot shadows",
                                            "Ambient occlusion", "Scene depth", "Scene", "Liquids",
                                            "Particle drawing", "Bloom", "Tone mapping and FXAA"});
    CHECK(total > 0.0);

    renderer.setGpuTiming(false);
    draw();
    const auto after = renderer.readPixels();
    REQUIRE(after);
    CHECK(std::ranges::equal(plain->rgba, after->rgba,
                             [](int a, int b) { return std::abs(a - b) <= 1; }));
}

} // namespace

TEST_CASE("the profiler's key shows and hides it over any game") {
    test::TempDir dir("profiler-game");
    dir.write("game.json", R"({"startScene": "scenes/main.json"})");
    dir.write("scenes/main.json", kScene);
    dir.write("scripts/busy.lua", kBusy);
    const auto settings = GameSettings::load(dir.path());
    REQUIRE(settings);
    CHECK(settings->profilerKey == "F3");
    Harness game(headless(*settings), *settings);
    REQUIRE(game.onStart());
    game.frames(3);
    CHECK_FALSE(game.profilerVisible());
    CHECK(game.profiler().report().frames == 0);
    const std::size_t drawn = game.renderer().commands().size();

    game.press(SDL_SCANCODE_F3);
    CHECK(game.profilerVisible());
    CHECK_FALSE(game.input().keyDown(Key::F3));
    game.frames(5);
    CHECK(game.renderer().commands().size() > drawn);
    const ProfileReport report = game.profiler().report();
    CHECK(report.frames == 4); // from the end of the first one
    REQUIRE(find(report.cpu, "scripts/busy.lua") != nullptr);
    CHECK(find(report.cpu, "scripts/busy.lua")->depth == 2);
    REQUIRE(find(report.cpu, "Counting") != nullptr);
    CHECK(find(report.cpu, "Counting")->depth == 3);
    CHECK(find(report.cpu, "Physics") != nullptr);
    CHECK(game.scripts().errorCount() == 0);
    CHECK(game.scripts().run("assert(found and profiler.visible())"));

    CHECK(game.scripts().run("profiler.show(false)"));
    CHECK_FALSE(game.profilerVisible());
    game.frames(2);
    CHECK(game.renderer().commands().size() == drawn);
    CHECK_FALSE(game.profiler().recording());

    // On a phone, four fingers at once.
    for (SDL_FingerID id = 1; id <= 4; ++id) {
        CHECK_FALSE(game.profilerVisible());
        game.finger(SDL_EVENT_FINGER_DOWN, id);
    }
    CHECK(game.profilerVisible());
    game.finger(SDL_EVENT_FINGER_UP, 4);
    game.finger(SDL_EVENT_FINGER_DOWN, 4);
    CHECK_FALSE(game.profilerVisible());
    for (SDL_FingerID id = 1; id <= 4; ++id) {
        game.finger(SDL_EVENT_FINGER_UP, id);
    }

    CHECK(game.scripts().run(R"(
        graphics.setQuality("medium")
        assert(graphics.quality() == "medium")
        graphics.setQuality({preset = "low", lines = 900})
        assert(graphics.quality() == "custom")
        assert(not pcall(graphics.setQuality, "best"))
    )"));
    CHECK(game.settings().quality.lines == 900);
    game.onShutdown();
}

TEST_CASE("a game can move the profiler to another key, or have none") {
    test::TempDir dir("profiler-key");
    dir.write("game.json", R"({"profilerKey": ""})");
    auto settings = GameSettings::load(dir.path());
    REQUIRE(settings);
    {
        Harness game(headless(*settings), *settings);
        REQUIRE(game.onStart());
        game.press(SDL_SCANCODE_F3);
        CHECK_FALSE(game.profilerVisible());
        game.onShutdown();
    }
    dir.write("game.json", R"({"profilerKey": "F9"})");
    settings = GameSettings::load(dir.path());
    REQUIRE(settings);
    {
        Harness game(headless(*settings), *settings);
        REQUIRE(game.onStart());
        game.press(SDL_SCANCODE_F3);
        CHECK_FALSE(game.profilerVisible());
        game.press(SDL_SCANCODE_F9);
        CHECK(game.profilerVisible());
        game.onShutdown();
    }
    std::string error;
    dir.write("game.json", R"({"profilerKey": "Banana"})");
    CHECK_FALSE(GameSettings::load(dir.path(), &error));
    CHECK(error.find("Banana") != std::string::npos);
}

TEST_CASE("timing GPU passes names them and leaves the picture alone") {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    if (SDL_Init(SDL_INIT_VIDEO)) {
        compareTimedPicture();
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    } else {
        MESSAGE("skipped: no video subsystem");
    }
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
}
