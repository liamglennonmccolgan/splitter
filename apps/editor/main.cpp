// The Splitter editor for games made only of data (scenes, Lua scripts, and
// assets, with no C++ of their own), such as the isometric RPG sample:
//
//   splitter_editor [--assets DIR] [--select NAME] [--brush NAME] [--effect PATH] [--play]
//                   [--language CODE] [--check-translations] [--headless] [--frames N]
//                   [--screenshot FILE]
//
// --check-translations compares the game's languages, lists what is missing or does not fit, and
// exits (with 1 if there was anything).
//
// DIR is a game's assets folder (the one holding game.json); it defaults to
// the RPG sample's. A game with its own C++ components or systems runs the
// editor from its own executable instead: `splitter_platformer --editor`.
#include <splitter/assets/AssetManager.hpp>
#include <splitter/core/Log.hpp>
#include <splitter/editor/Editor.hpp>
#include <splitter/loc/Localization.hpp>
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

    std::string assetRoot = SPLITTER_EDITOR_DEFAULT_ASSETS;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string_view(argv[i]) == "--assets") {
            assetRoot = argv[i + 1];
        }
    }

    std::string error;
    const auto settings = splitter::GameSettings::load(assetRoot, &error);
    if (!settings) {
        splitter::log::error("Cannot open a game: {}", error);
        splitter::log::error("Usage: splitter_editor --assets <folder with game.json>");
        return 1;
    }
    if (std::any_of(argv + 1, argv + argc,
                    [](std::string_view arg) { return arg == "--check-translations"; })) {
        const splitter::AssetManager assets(assetRoot);
        splitter::Localization localization(assets);
        localization.load(settings->localeFolder, settings->sourceLanguage);
        return localization.logProblems() == 0 ? 0 : 1;
    }
    splitter::AppConfig config = settings->appConfig();
    config.width = std::max(config.width, 1600);
    config.height = std::max(config.height, 900);
    splitter::parseCommandLine(argc, argv, config);

    auto game = std::make_unique<splitter::Game>(config, *settings);
    splitter::attachEditor(*game, splitter::editorOptions(argc, argv));
    return splitter::runApp(std::move(game));
}
