// Sandbox: the smallest possible Splitter program. Opens a window and runs the
// main loop until it is closed. Run with --headless --frames 60 for a smoke test.
#include <splitter/core/Application.hpp>

#define SDL_MAIN_HANDLED
#include <SDL3/SDL_main.h>

#include <memory>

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

    // runApp (rather than app.run()) also works in a browser; see Application.hpp.
    return splitter::runApp(std::make_unique<Sandbox>(config));
}
