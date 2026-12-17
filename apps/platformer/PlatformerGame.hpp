#pragma once
// The platformer sample's game class. Almost everything about the game lives
// in assets/: the level, tuning values, and rules are data and Lua. The C++
// side only switches on the platformer kit.

#include <splitter/kits/platformer/Platformer.hpp>
#include <splitter/runtime/Game.hpp>

namespace sample {

class PlatformerGame : public splitter::Game {
public:
    using Game::Game;

protected:
    void registerComponents(splitter::ComponentRegistry& registry) override {
        splitter::platformer::registerComponents(registry);
    }

    void bindScripts(splitter::ScriptEngine& scripts) override {
        splitter::platformer::bindScripts(scripts, world());
    }

    void onSimulate(float dt) override {
        splitter::platformer::updateControllers(world(), input(), dt);
        splitter::platformer::moveBodies(world(), dt);
    }
};

} // namespace sample
