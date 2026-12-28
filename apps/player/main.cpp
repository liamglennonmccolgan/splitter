// Runs any game made only of data (scenes, Lua scripts, and assets), with nothing to compile:
//
//   splitter_player [--assets DIR] [--headless] [--frames N] [--screenshot FILE] ...
//
// DIR is the folder with game.json. Without it, the player opens the folder named "assets"
// beside itself, so a finished game is a copy of this program (under any name) and its assets.
//
// A sample with no C++ of its own (apps/racing) builds this file with SPLITTER_GAME_ASSETS set
// to its folder, which also makes it an app for phones and the web.
#include <splitter/core/Log.hpp>
#ifdef SPLITTER_WITH_EDITOR
#include <splitter/editor/Editor.hpp>
#endif
#include <splitter/runtime/Game.hpp>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

int main(int argc, char** argv) {
    SDL_SetMainReady();

#ifdef SPLITTER_GAME_ASSETS
    std::string assetRoot = SPLITTER_GAME_ASSETS;
#else
    const char* besideProgram = SDL_GetBasePath();
    std::string assetRoot = std::string(besideProgram != nullptr ? besideProgram : "") + "assets";
#endif
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string_view(argv[i]) == "--assets") {
            // As typed, a relative path starts from the current folder.
            assetRoot = std::filesystem::absolute(argv[i + 1]).generic_string();
        }
    }

    std::string error;
    const auto settings = splitter::GameSettings::load(assetRoot, &error);
    if (!settings) {
        splitter::log::error("Cannot start: {}", error);
        splitter::log::error("Usage: splitter_player --assets <folder with game.json>");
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
