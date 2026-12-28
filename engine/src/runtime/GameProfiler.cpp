// The Game's side of profiling: its key, the `profiler` Lua module, and the
// times that come back from the GPU.

#include "platform/Scancodes.hpp"
#include "runtime/ProfilerOverlay.hpp"
#include "splitter/platform/Input.hpp"
#include "splitter/runtime/Game.hpp"
#include "splitter/script/ScriptEngine.hpp"
#include "json/Json.hpp"

#include <SDL3/SDL.h>

namespace splitter {

void Game::showProfiler(bool show) {
    if (show == profilerVisible()) {
        return;
    }
    m_profilerOverlay = show ? std::make_unique<ProfilerOverlay>() : nullptr;
    m_profiler.setEnabled(show || config().profile);
}

bool Game::handleProfilerKey(const SDL_Event& event) {
    if ((event.type != SDL_EVENT_KEY_DOWN && event.type != SDL_EVENT_KEY_UP) ||
        m_settings.profilerKey.empty() ||
        keyFromScancode(static_cast<int>(event.key.scancode)) !=
            keyFromName(m_settings.profilerKey)) {
        return false;
    }
    if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat) {
        showProfiler(!profilerVisible());
    }
    return true;
}

void Game::countFingers(const SDL_Event& event) {
    if (event.type == SDL_EVENT_FINGER_DOWN) {
        if (m_fingers.insert(event.tfinger.fingerID).second && m_fingers.size() == 4 &&
            !m_settings.profilerKey.empty()) {
            showProfiler(!profilerVisible());
        }
    } else if (event.type == SDL_EVENT_FINGER_UP) {
        m_fingers.erase(event.tfinger.fingerID);
    } else if (event.type == SDL_EVENT_FINGER_CANCELED) {
        m_fingers.clear();
    }
}

void Game::endProfiledFrame() {
    m_profiler.nextFrame();
    m_renderer.setGpuTiming(m_profiler.enabled());
    for (const auto& passes : m_renderer.takeGpuTimes()) {
        m_profiler.addGpuFrame(passes);
    }
}

void Game::bindProfilerScripts() {
    // profiler.show([on]): shows (or, with false, hides) the profiler.
    m_scripts->bind("profiler", "show", [this](ScriptCall& call) {
        const bool on = call.isNil(1) || call.boolean(1);
        if (!call.failed()) {
            showProfiler(on);
        }
    });
    m_scripts->bind("profiler", "visible",
                    [this](ScriptCall& call) { call.push(profilerVisible()); });
    // profiler.begin(name) ... profiler.finish(): a row of the script's own.
    m_scripts->bind("profiler", "begin", [this](ScriptCall& call) {
        const std::string name = call.string(1);
        if (!call.failed()) {
            m_profiler.beginManual(name);
        }
    });
    m_scripts->bind("profiler", "finish", [this](ScriptCall& call) {
        if (!m_profiler.finishManual() && m_profiler.recording()) {
            call.fail("profiler.finish: no profiler.begin before it in this function");
        }
    });
    // profiler.stats(): the last second in numbers, or nil if nothing was measured.
    m_scripts->bind("profiler", "stats", [this](ScriptCall& call) {
        const ProfileReport report = m_profiler.report();
        if (report.frames == 0) {
            call.pushNil();
            return;
        }
        const auto rows = [](const std::vector<ProfileRow>& from) {
            json::Value list = json::Value::array();
            for (const ProfileRow& row : from) {
                list.push_back({{"name", row.name},
                                {"depth", row.depth},
                                {"ms", row.ms},
                                {"worst", row.worst},
                                {"calls", row.calls}});
            }
            return list;
        };
        const json::Value stats{{"frames", report.frames}, {"frameMs", report.frameMs},
                                {"cpuMs", report.cpuMs},   {"gpuMs", report.gpuMs},
                                {"cpu", rows(report.cpu)}, {"gpu", rows(report.gpu)}};
        call.pushJson(stats.dump());
    });
}

} // namespace splitter
