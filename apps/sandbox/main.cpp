// Sandbox: the smallest possible Splitter program. Opens a window and runs the
// main loop until it is closed. Run with --headless --frames 60 for a smoke test.
#include <splitter/core/Application.hpp>

#define SDL_MAIN_HANDLED
#include <SDL3/SDL_main.h>

namespace {

class Sandbox final : public splitter::Application {
public:
    using Application::Application;
};

} // namespace

int main(int argc, char** argv) {
    SDL_SetMainReady();

    splitter::AppConfig config;
    config.title = "Splitter Sandbox";
    splitter::parseCommandLine(argc, argv, config);

    Sandbox app(config);
    return app.run();
}
