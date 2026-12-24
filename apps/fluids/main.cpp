// A bench for trying out liquids by hand: a glass tank of free liquid beside a
// pool of water. Press a ball into them, stir, blast, pour, and drain with the
// mouse, drop things in, tilt the tank, break its dam, and raise the pool's bed,
// while a panel measures what the liquids do. Everything is data under assets/
// and hot-reloads while it runs: no game-specific C++ at all.
//
//   splitter_fluids [--assets DIR] [--editor [--select NAME] [--play]] [--headless] [--frames N]
//   [--screenshot FILE]
#include <splitter/core/Log.hpp>
#ifdef SPLITTER_WITH_EDITOR
#include <splitter/editor/Editor.hpp>
#endif
#include <splitter/runtime/Game.hpp>

#define SDL_MAIN_HANDLED
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

int main(int argc, char** argv) {
    SDL_SetMainReady();

    // Defaults to the source tree's assets so edits hot-reload during development.
    std::string assetRoot = SPLITTER_FLUIDS_ASSETS;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string_view(argv[i]) == "--assets") {
            assetRoot = argv[i + 1];
        }
    }

    std::string error;
    const auto settings = splitter::GameSettings::load(assetRoot, &error);
    if (!settings) {
        splitter::log::error("Cannot start: {}", error);
        return 1;
    }
    splitter::AppConfig config = settings->appConfig();
    splitter::parseCommandLine(argc, argv, config);

#ifdef SPLITTER_WITH_EDITOR
    const bool editor = splitter::editorRequested(argc, argv);
    if (editor) {
        // Room for the panels around the scene view.
        config.width = std::max(config.width, 1600);
        config.height = std::max(config.height, 900);
    }
#endif
    auto game = std::make_unique<splitter::Game>(config, *settings);
#ifdef SPLITTER_WITH_EDITOR
    if (editor) {
        splitter::attachEditor(*game, splitter::editorOptions(argc, argv));
    }
#endif
    return splitter::runApp(std::move(game));
}
