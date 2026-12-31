// How much work 3D pictures are: the settings in game.json, the `graphics` Lua module, and a
// resolution that follows the frame rate.

#include "splitter/core/Log.hpp"
#include "splitter/runtime/Game.hpp"

#include "splitter/ecs/World.hpp"
#include "splitter/render/Components.hpp"

#include "splitter/script/ScriptEngine.hpp"
#include "json/Json.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <bit>

namespace splitter {

namespace {

/// Shadow maps have sides of a power of two, no larger than every GPU can take.
bool validShadowSize(int size, int most) {
    return size >= 64 && size <= most && std::has_single_bit(static_cast<unsigned>(size));
}

/// "low", or {"preset": "low", "lines": 900, ...}, whose preset is "high" if left out.
std::optional<Quality3D> readQuality(const json::Value& from, std::string* error) {
    const auto fail = [&](const std::string& why) {
        if (error != nullptr) {
            *error = why;
        }
        return std::nullopt;
    };
    std::string name = "high";
    if (from.is_string()) {
        name = from.get<std::string>();
    } else if (!from.is_object()) {
        return fail("a quality is \"high\", \"medium\", \"low\", or an object");
    } else if (const auto preset = from.find("preset"); preset != from.end()) {
        name = preset->is_string() ? preset->get<std::string>() : preset->dump();
    }
    auto quality = Quality3D::preset(name);
    if (!quality) {
        return fail("no quality is named '" + name + "' (use high, medium, or low)");
    }
    if (!from.is_object()) {
        return quality;
    }
    for (const auto& [key, value] : from.items()) {
        const auto number = [&](auto& out) {
            if (value.is_number()) {
                out = value.get<std::remove_reference_t<decltype(out)>>();
            }
            return value.is_number();
        };
        const auto flag = [&](bool& out) {
            if (value.is_boolean()) {
                out = value.get<bool>();
            }
            return value.is_boolean();
        };
        const bool known = key == "preset" || (key == "lines" && number(quality->lines)) ||
                           (key == "minLines" && number(quality->minLines)) ||
                           (key == "targetFps" && number(quality->targetFps)) ||
                           (key == "msaa" && number(quality->msaa)) ||
                           (key == "ambientOcclusion" && flag(quality->ambientOcclusion)) ||
                           (key == "softParticles" && flag(quality->softParticles)) ||
                           (key == "sunShadowSize" && number(quality->sunShadowSize)) ||
                           (key == "lightShadowSize" && number(quality->lightShadowSize)) ||
                           (key == "smoothShadows" && flag(quality->smoothShadows)) ||
                           (key == "detailedLiquids" && flag(quality->detailedLiquids)) ||
                           (key == "compactColor" && flag(quality->compactColor));
        if (!known) {
            return fail("invalid quality setting '" + key + "'");
        }
    }
    if (quality->lines < 0 || quality->minLines < 0 || !(quality->targetFps >= 1.0f)) {
        return fail("quality: lines and minLines are 0 or more, and targetFps 1 or more");
    }
    if (!validShadowSize(quality->sunShadowSize, 8192) ||
        !validShadowSize(quality->lightShadowSize, 2048)) {
        return fail("quality: shadow sizes are powers of two, from 64 to 8192 for sunShadowSize "
                    "and to 2048 for lightShadowSize");
    }
    quality->msaa = std::clamp(quality->msaa, 1, 8);
    return quality;
}

} // namespace

Quality3D GameSettings::defaultQuality() {
#if defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS)
    return *Quality3D::preset("low");
#else
    return {};
#endif
}

bool GameSettings::loadQuality(const std::string& text, std::string* error) {
    const auto doc = json::parse(text, error);
    if (!doc) {
        return false;
    }
#if defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS)
    constexpr const char* kMine = "phoneQuality";
#else
    constexpr const char* kMine = "quality";
#endif
    // Both are checked everywhere, so that a mistake shows before the game is on a phone.
    for (const char* key : {"quality", "phoneQuality"}) {
        const auto found = doc->find(key);
        if (found == doc->end()) {
            continue;
        }
        const auto read = readQuality(*found, error);
        if (!read) {
            return false;
        }
        if (std::string_view(key) == kMine) {
            quality = *read;
        }
    }
    return true;
}

void Game::startGraphics() {
    if (!config().quality.empty()) {
        if (const auto preset = Quality3D::preset(config().quality)) {
            m_settings.quality = *preset;
        } else {
            log::warn("Ignoring --quality '{}': use high, medium, or low", config().quality);
        }
    }
    setQuality(m_settings.quality);
}

void Game::setQuality(const Quality3D& quality) {
    m_settings.quality = quality;
    m_renderer3D.setQuality(quality);
    m_shorterSide = 0; // starts the governor over
}

void Game::followFrameRate(double delta) {
    if (m_renderer3D.backend() != Renderer3D::Backend::Gpu) {
        return;
    }
    const Quality3D& quality = m_settings.quality;
    const Vec2 size = m_renderer3D.outputSize();
    const int shorter = static_cast<int>(std::min(size.x, size.y));
    if (shorter != m_shorterSide) {
        m_shorterSide = shorter;
        double fps = quality.targetFps;
        if (const SDL_DisplayMode* mode =
                SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window()));
            mode != nullptr && mode->refresh_rate > 1.0f) {
            fps = std::min(fps, static_cast<double>(mode->refresh_rate));
        }
        const int most = quality.lines > 0 ? std::min(quality.lines, shorter) : shorter;
        m_governor.reset(quality.minLines, most, 1.0 / fps);
        m_renderer3D.setLines(m_governor.lines());
        return;
    }
    if (m_governor.frame(delta, m_renderer.presentSeconds())) {
        m_renderer3D.setLines(m_governor.lines());
        log::info("Drawing 3D with {} lines, to follow the frame rate", m_governor.lines());
    }
}

void Game::bindGraphicsScripts() {
    // shader.set(entity, name, value): sets a uniform of its SpriteShader to a number, a list of
    // numbers, or the path of an image, or with nil back to what the shader says; false if the
    // entity has no SpriteShader.
    m_scripts->bind("shader", "set", [this](ScriptCall& call) {
        const Entity e = call.entity(1);
        std::string name = call.string(2);
        if (call.failed()) {
            return;
        }
        auto* shader = m_world.get<SpriteShader>(e);
        if (shader == nullptr) {
            call.push(false);
            return;
        }
        if (call.isNil(3)) {
            shader->values.erase(name);
        } else if (call.isNumber(3)) {
            shader->values[std::move(name)] =
                std::vector<float>{static_cast<float>(call.number(3))};
        } else if (call.isTable(3)) {
            const auto numbers = call.numbers(3);
            if (call.failed()) {
                return;
            }
            std::vector<float> values;
            for (const double number : numbers) {
                values.push_back(static_cast<float>(number));
            }
            shader->values[std::move(name)] = std::move(values);
        } else {
            std::string path = call.string(3);
            if (call.failed()) {
                return;
            }
            shader->values[std::move(name)] = std::move(path);
        }
        call.push(true);
    });
    // graphics.setQuality("low"), or a table of settings as in game.json.
    m_scripts->bind("graphics", "setQuality", [this](ScriptCall& call) {
        const std::string text = call.json(1);
        if (call.failed()) {
            return;
        }
        std::string error;
        const auto doc = json::parse(text, &error);
        const auto quality = doc ? readQuality(*doc, &error) : std::nullopt;
        if (quality) {
            setQuality(*quality);
        } else {
            call.fail("graphics.setQuality: " + error);
        }
    });
    // graphics.quality(): "high", "medium", "low", or "custom".
    m_scripts->bind("graphics", "quality", [this](ScriptCall& call) {
        for (const char* name : {"high", "medium", "low"}) {
            if (*Quality3D::preset(name) == m_settings.quality) {
                call.push(std::string(name));
                return;
            }
        }
        call.push(std::string("custom"));
    });
    // graphics.resolution(): the width and height that 3D is drawn at.
    m_scripts->bind("graphics", "resolution", [this](ScriptCall& call) {
        const Vec2 size = m_renderer3D.sceneSize();
        call.push(static_cast<double>(size.x));
        call.push(static_cast<double>(size.y));
    });
}

} // namespace splitter
