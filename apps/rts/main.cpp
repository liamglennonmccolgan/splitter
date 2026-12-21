// Real-time strategy sample: a few hundred units on an open map. Drag a box
// or click to select, right-click to send the selection there in formation;
// units find their way around rocks and each other. The map and the controls
// are data under assets/, and the commander script holds the rules.
//
//   splitter_rts [--assets DIR] [--editor [--select NAME] [--play]] [--headless] [--frames N]
//   [--screenshot FILE] [--host IPv4 | --join ADDRESS] [--port 24561]
#include "RtsGame.hpp"

#include <splitter/core/Log.hpp>
#ifdef SPLITTER_WITH_EDITOR
#include <splitter/editor/Editor.hpp>
#endif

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
    std::string assetRoot = SPLITTER_RTS_ASSETS;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string_view(argv[i]) == "--assets") {
            assetRoot = argv[i + 1];
        }
    }

    std::string error;
    auto settings = splitter::GameSettings::load(assetRoot, &error);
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
    // A local scene reload would reset only one player's turn state.
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--host" || arg == "--join") {
            settings->hotReload = false;
        }
    }
    auto game = std::make_unique<sample::RtsGame>(config, *settings);
    if (!game->network().configure(argc, argv, 24561)) {
        splitter::log::error("Cannot start RTS network session");
        return 1;
    }
    game->network().enableLockstep();
#ifdef SPLITTER_WITH_EDITOR
    if (editor) {
        splitter::attachEditor(*game, splitter::editorOptions(argc, argv));
    }
#endif
    return splitter::runApp(std::move(game));
}
