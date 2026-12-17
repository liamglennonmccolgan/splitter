#pragma once
// The RTS sample's game class. The map, units, and controls live in assets/;
// the C++ side only switches on the RTS kit (selection and formation orders).

#include <splitter/kits/rts/Rts.hpp>
#include <splitter/nav/Navigation.hpp>
#include <splitter/runtime/Game.hpp>

namespace sample {

class RtsGame : public splitter::Game {
public:
    using Game::Game;

protected:
    void registerComponents(splitter::ComponentRegistry& registry) override {
        splitter::rts::registerComponents(registry);
    }

    void bindScripts(splitter::ScriptEngine& scripts) override {
        splitter::rts::bindScripts(scripts, world(), *nav(), [this] {
            return splitter::rts::ScreenView{renderer3D().viewProjection(),
                                             renderer3D().outputSize()};
        });
    }
};

} // namespace sample
