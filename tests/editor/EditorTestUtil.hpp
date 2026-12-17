#pragma once
// Runs a headless game with the editor attached and calls test code on chosen
// frames, so a test can drive the editor the way a person would, step by step.

#include "TestUtil.hpp"

#include <splitter/editor/Editor.hpp>
#include <splitter/editor/EditorState.hpp>
#include <splitter/runtime/Game.hpp>

#include <functional>
#include <map>
#include <memory>

namespace test {

/// Calls `steps[frame]` on the matching frame (counted from 1), after the editor's own frame.
class FrameScript final : public splitter::GameTool {
public:
    using Step = std::function<void(splitter::Game&, splitter::EditorState&)>;
    FrameScript(splitter::Editor& editor, std::map<int, Step> steps)
        : m_editor(editor), m_steps(std::move(steps)) {}

    void onFrame(splitter::Game& game, double /*delta*/) override {
        ++m_frame;
        if (const auto it = m_steps.find(m_frame); it != m_steps.end()) {
            it->second(game, *m_editor.state());
        }
    }

private:
    splitter::Editor& m_editor;
    std::map<int, Step> m_steps;
    int m_frame = 0;
};

/// Runs `game` headless for `frames` frames with an editor and the scripted steps.
inline int runWithEditor(splitter::Game& game, std::map<int, FrameScript::Step> steps,
                         splitter::EditorOptions options = {}) {
    splitter::Editor& editor = splitter::attachEditor(game, std::move(options));
    game.addTool(std::make_unique<FrameScript>(editor, std::move(steps)));
    return game.run();
}

inline splitter::AppConfig headlessConfig(const splitter::GameSettings& settings, int frames) {
    splitter::AppConfig config = settings.appConfig();
    config.headless = true;
    config.maxFrames = static_cast<std::uint64_t>(frames);
    return config;
}

} // namespace test
