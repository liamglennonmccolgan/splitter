// First-person sample: walk around a room, climb stairs, ride a moving
// platform, and knock crates over by shooting them. Edit anything under
// assets/ while it runs and the change appears within a moment: the room
// (scenes/room.json), the rules (scripts/*.lua), and the controls
// (config/input.json).
//
//   splitter_fps [--assets DIR] [--editor [--select NAME] [--play]] [--headless] [--frames N]
//   [--screenshot FILE]
#include "FpsGame.hpp"

#include <splitter/core/Log.hpp>
#ifdef SPLITTER_WITH_EDITOR
#include <splitter/editor/Editor.hpp>
#endif

#define SDL_MAIN_HANDLED
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <charconv>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

int main(int argc, char** argv) {
    SDL_SetMainReady();

    // Defaults to the source tree's assets so edits hot-reload during development.
    std::string assetRoot = SPLITTER_FPS_ASSETS;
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
    auto game = std::make_unique<sample::FpsGame>(config, *settings);
    std::string_view host, join;
    std::uint16_t port = 24560;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg != "--host" && arg != "--join" && arg != "--port")
            continue;
        if (++i == argc) {
            splitter::log::error("Missing value for {}", arg);
            return 1;
        }
        const std::string_view value(argv[i]);
        if (arg == "--host")
            host = value;
        if (arg == "--join")
            join = value;
        if (arg == "--port") {
            const auto* end = value.data() + value.size();
            const auto result = std::from_chars(value.data(), end, port);
            if (result.ec != std::errc{} || result.ptr != end || port == 0) {
                splitter::log::error("Invalid network port");
                return 1;
            }
        }
    }
    if ((!host.empty() && !join.empty()) || (!host.empty() && !game->network().host(host, port)) ||
        (!join.empty() && !game->network().join(join, port))) {
        splitter::log::error("Cannot start FPS network session");
        return 1;
    }
#ifdef SPLITTER_WITH_EDITOR
    if (editor) {
        splitter::attachEditor(*game, splitter::editorOptions(argc, argv));
    }
#endif
    return splitter::runApp(std::move(game));
}
