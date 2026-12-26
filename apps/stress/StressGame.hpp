#pragma once
// The stress scenes' game class: the scenes are data under assets/ and assets2d/, and
// this only tells their scripts how much of everything to make.

#include <splitter/runtime/Game.hpp>

#include <algorithm>
#include <utility>

namespace sample {

class StressGame : public splitter::Game {
public:
    StressGame(splitter::AppConfig config, splitter::GameSettings settings, double scale)
        : Game(std::move(config), std::move(settings)), m_scale(std::max(scale, 0.0)) {}

protected:
    void bindScripts(splitter::ScriptEngine& scripts) override {
        // stress.count(n): how many to make when the scene's usual number is n.
        scripts.bind("stress", "count", [this](splitter::ScriptCall& call) {
            const double usual = call.number(1);
            if (!call.failed()) {
                call.push(static_cast<double>(static_cast<int>(usual * m_scale + 0.5)));
            }
        });
    }

private:
    double m_scale;
};

} // namespace sample
