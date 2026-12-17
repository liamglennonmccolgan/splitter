// Platformer sample: run and jump through a tile level, collect coins, reach
// the flag. Edit anything under assets/ while it runs and the change appears
// within a moment: the level layout and tuning (scenes/level1.json), the rules
// (scripts/*.lua), the controls (config/input.json), and the art and sounds.
//
//   splitter_platformer [--assets DIR] [--headless] [--frames N]
#include "PlatformerGame.hpp"

#include <splitter/core/Log.hpp>

#define SDL_MAIN_HANDLED
#include <SDL3/SDL_main.h>

#include <string>
#include <string_view>

int main(int argc, char** argv) {
    SDL_SetMainReady();

    // Defaults to the source tree's assets so edits hot-reload during development.
    std::string assetRoot = SPLITTER_PLATFORMER_ASSETS;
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

    sample::PlatformerGame game(config, *settings);
    return game.run();
}
