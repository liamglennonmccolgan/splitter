// Scenes that ask a lot of the engine, for measuring what slows down and by how much.
// See "Stress scenes" in docs/ARCHITECTURE.md.
//
//   splitter_stress [--scene battle|horde|demolition|city|flood|storm|swarm] [--scale N]
//   [--profile] [--editor [--select NAME] [--play]] [--headless] [--frames N]
//   [--screenshot FILE]
//
// --scale 2 makes twice as many of everything, 0.1 a tenth.
#include "StressGame.hpp"

#include <splitter/core/Log.hpp>
#ifdef SPLITTER_WITH_EDITOR
#include <splitter/editor/Editor.hpp>
#endif

#define SDL_MAIN_HANDLED
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

int main(int argc, char** argv) {
    SDL_SetMainReady();

    std::string scene = "battle";
    double scale = 1.0;
    for (int i = 1; i + 1 < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--scene") {
            scene = argv[i + 1];
        } else if (arg == "--scale") {
            scale = std::strtod(argv[i + 1], nullptr);
        }
    }

    // 2D scenes are a game of their own, because a game is either 2D or 3D.
    const std::string file = "scenes/" + scene + ".json";
    std::string assetRoot = std::string(SPLITTER_STRESS_DIR) + "/assets";
    if (std::filesystem::exists(std::string(SPLITTER_STRESS_DIR) + "/assets2d/" + file)) {
        assetRoot += "2d";
    }

    std::string error;
    auto settings = splitter::GameSettings::load(assetRoot, &error);
    if (!settings) {
        splitter::log::error("Cannot start: {}", error);
        return 1;
    }
    settings->startScene = file;
    splitter::AppConfig config = settings->appConfig();
    splitter::parseCommandLine(argc, argv, config);

#ifdef SPLITTER_WITH_EDITOR
    const bool editor = splitter::editorRequested(argc, argv);
    if (editor) {
        config.width = std::max(config.width, 1600);
        config.height = std::max(config.height, 900);
    }
#endif
    auto game = std::make_unique<sample::StressGame>(config, *settings, scale);
#ifdef SPLITTER_WITH_EDITOR
    if (editor) {
        splitter::attachEditor(*game, splitter::editorOptions(argc, argv));
    }
#endif
    return splitter::runApp(std::move(game));
}
