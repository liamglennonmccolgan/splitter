#pragma once
// The first-person sample's game class. The room, crates, and rules live in
// assets/; the C++ side only switches on the first-person kit.

#include <splitter/kits/fps/Fps.hpp>
#include <splitter/runtime/Game.hpp>

namespace sample {

class FpsGame : public splitter::Game {
public:
    using Game::Game;

protected:
    void registerComponents(splitter::ComponentRegistry& registry) override {
        splitter::fps::registerComponents(registry);
    }

    void onSimulate(float dt) override { splitter::fps::updateControllers(world(), input(), dt); }
};

} // namespace sample
