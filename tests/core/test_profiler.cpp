// The profiler's bookkeeping: trees of scopes, averages, and what is forgotten.
#include <splitter/core/Profiler.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

using namespace splitter;

namespace {

void work(double ms) {
    const auto end =
        std::chrono::steady_clock::now() + std::chrono::duration<double, std::milli>(ms);
    while (std::chrono::steady_clock::now() < end) {
    }
}

const ProfileRow* find(const std::vector<ProfileRow>& rows, const std::string& name) {
    const auto it = std::ranges::find(rows, name, &ProfileRow::name);
    return it == rows.end() ? nullptr : &*it;
}

} // namespace

TEST_CASE("profiler scopes do nothing without a running profiler") {
    REQUIRE(Profiler::current() == nullptr);
    { const ProfileScope scope("Nobody listens"); }
    Profiler profiler;
    const Profiler::Use use(profiler);
    { const ProfileScope scope("Off"); }
    profiler.nextFrame();
    CHECK(profiler.report().frames == 0);
    CHECK(profiler.report().text() == "No frames were measured.");
}

TEST_CASE("profiler adds scopes up into a tree, frame by frame") {
    Profiler profiler;
    profiler.setEnabled(true);
    CHECK_FALSE(profiler.recording()); // from the next frame on
    profiler.nextFrame();
    {
        const Profiler::Use use(profiler);
        for (int frame = 0; frame < 2; ++frame) {
            for (int step = 0; step < 3; ++step) {
                const ProfileScope simulation("Simulation");
                const ProfileScope physics("Physics");
                work(0.5);
            }
            {
                const ProfileScope physics("Physics"); // elsewhere: a row of its own
            }
            {
                const ProfileScope wait("Wait", true);
                work(2.0);
            }
            profiler.nextFrame();
        }
#ifndef __EMSCRIPTEN__
        // Another thread is not the game's.
        std::thread([] { const ProfileScope scope("Worker"); }).join();
#endif
    }
    CHECK(Profiler::current() == nullptr);

    const ProfileReport report = profiler.report(1e9);
    CHECK(report.frames == 2);
    REQUIRE(report.cpu.size() == 5);
    CHECK(report.cpu[0].name == "Simulation");
    CHECK(report.cpu[0].calls == doctest::Approx(3.0));
    CHECK(report.cpu[1].name == "Physics");
    CHECK(report.cpu[1].depth == 1);
    CHECK(report.cpu[1].ms >= 1.5);
    CHECK(report.cpu[1].worst >= report.cpu[1].ms);
    CHECK(report.cpu[0].ms >= report.cpu[1].ms);
    CHECK(report.cpu[2].name == "Physics");
    CHECK(report.cpu[2].depth == 0);
    CHECK(report.cpu[3].wait);
    CHECK(report.cpu[4].name == "Everything else");
    CHECK(report.frameMs >= 3.5);
    CHECK(report.cpuMs == doctest::Approx(report.frameMs - report.cpu[3].ms).epsilon(0.01));
    CHECK(report.gpu.empty());
    CHECK(report.text().find("  Physics") != std::string::npos);
    CHECK(profiler.history().size() == 2);
}

TEST_CASE("profiler reports recent frames, and starts over when turned on again") {
    Profiler profiler;
    const Profiler::Use use(profiler);
    profiler.setEnabled(true);
    profiler.nextFrame();
    { const ProfileScope scope("Once"); }
    profiler.nextFrame();
    CHECK(find(profiler.report().cpu, "Once") != nullptr);
    for (std::size_t i = 0; i < Profiler::kHistory + 10; ++i) {
        profiler.nextFrame();
    }
    CHECK(profiler.report(1e9).frames == Profiler::kHistory);
    CHECK(find(profiler.report(1e9).cpu, "Once") == nullptr);
    CHECK(profiler.report(0.0).frames == 1);

    { const ProfileScope scope("Screenshot"); }
    profiler.skipFrame();
    profiler.nextFrame();
    CHECK(find(profiler.report().cpu, "Screenshot") == nullptr);
    { const ProfileScope scope("Next"); }
    profiler.nextFrame();
    CHECK(find(profiler.report().cpu, "Next") != nullptr);

    profiler.setEnabled(false);
    profiler.nextFrame();
    CHECK(profiler.report().frames > 0); // still there to read
    profiler.setEnabled(true);
    profiler.nextFrame();
    CHECK(profiler.report().frames == 0);
}

TEST_CASE("profiler survives scripts that forget to finish, or finish too much") {
    Profiler profiler;
    const Profiler::Use use(profiler);
    profiler.setEnabled(true);
    profiler.nextFrame();
    {
        const ProfileScope scope("Script");
        CHECK_FALSE(profiler.finishManual()); // must not end the engine's own scope
        profiler.beginManual("Mine");
        CHECK(profiler.finishManual());
        profiler.beginManual("Forgotten");
        profiler.beginManual("Forgotten too");
    }
    CHECK(profiler.depth() == 0);
    profiler.nextFrame();
    const ProfileReport report = profiler.report();
    REQUIRE(find(report.cpu, "Forgotten too") != nullptr);
    CHECK(find(report.cpu, "Forgotten too")->depth == 2);
    CHECK(find(report.cpu, "Mine")->depth == 1);
}

TEST_CASE("profiler averages GPU passes and leaves waiting out of their sum") {
    Profiler profiler;
    profiler.setEnabled(true);
    profiler.nextFrame();
    profiler.nextFrame();
    profiler.nextFrame();
    using Passes = std::vector<GpuPassTime>;
    profiler.addGpuFrame(Passes{{"Scene", 2.0}, {"Present", 9.0, true}});
    // A pass that only some frames have is shown where it runs.
    profiler.addGpuFrame(Passes{{"Scene", 4.0}, {"Particles", 1.0}, {"Present", 9.0, true}});
    const ProfileReport report = profiler.report();
    REQUIRE(report.gpu.size() == 3);
    CHECK(report.gpu[0].name == "Scene");
    CHECK(report.gpu[0].ms == doctest::Approx(3.0));
    CHECK(report.gpu[0].worst == doctest::Approx(4.0));
    CHECK(report.gpu[1].name == "Particles");
    CHECK(report.gpu[1].ms == doctest::Approx(0.5));
    CHECK(report.gpu[2].wait);
    CHECK(report.gpuMs == doctest::Approx(3.5));
}
