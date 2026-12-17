// Real-time strategy sample: a few hundred units on an open map. Drag a box
// or click to select, right-click to send the selection there in formation;
// units find their way around rocks and each other. The map and the controls
// are data under assets/, and the commander script holds the rules.
//
//   splitter_rts [--assets DIR] [--headless] [--frames N] [--screenshot FILE]
#include "RtsGame.hpp"

#include <splitter/core/Log.hpp>

#define SDL_MAIN_HANDLED
#include <SDL3/SDL_main.h>

#include <string>
#include <string_view>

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
    const auto settings = splitter::GameSettings::load(assetRoot, &error);
    if (!settings) {
        splitter::log::error("Cannot start: {}", error);
        return 1;
    }
    splitter::AppConfig config = settings->appConfig();
    splitter::parseCommandLine(argc, argv, config);

    sample::RtsGame game(config, *settings);
    return game.run();
}
