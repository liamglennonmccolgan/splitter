// Screens of every size, and fingers on them: the interface scale, notches, on-screen controls,
// and what happens when a phone puts the game in the background.
#include "splitter/render/RenderSystem.hpp"
#include "splitter/runtime/Game.hpp"
#include "splitter/ui/TouchControls.hpp"
#include "splitter/ui/Ui.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <vector>

namespace splitter {

namespace {

#if defined(__ANDROID__)
constexpr bool kPhone = true;
#else
constexpr bool kPhone = false;
#endif

} // namespace

bool Game::touchShown() const {
    return config().touch || m_input.device() == InputDevice::Touch;
}

void Game::updateScreen() {
    const Vec2 size = m_renderer.outputSize();
    float scale = 1.0f;
    if (m_settings.uiScaling == GameSettings::UiScaling::Fixed) {
        scale = m_settings.uiScale;
    } else if (m_settings.uiScaling == GameSettings::UiScaling::Fit || kPhone) {
        scale = std::min(size.x / static_cast<float>(std::max(m_settings.width, 1)),
                         size.y / static_cast<float>(std::max(m_settings.height, 1)));
    }
    m_renderer.setUiScale(std::clamp(scale, 0.1f, 20.0f));

    std::optional<Rect> safe;
    int width = 0;
    int height = 0;
    SDL_Rect area;
    if (window() != nullptr && !m_renderer.viewport() &&
        SDL_GetWindowSize(window(), &width, &height) && width > 0 && height > 0 &&
        SDL_GetWindowSafeArea(window(), &area) && area.w > 0 && area.h > 0) {
        // It is in the window's units, which are not always pixels.
        const float x = size.x / static_cast<float>(width);
        const float y = size.y / static_cast<float>(height);
        safe = Rect{static_cast<float>(area.x) * x, static_cast<float>(area.y) * y,
                    static_cast<float>(area.w) * x, static_cast<float>(area.h) * y};
    }
    m_renderer.setSafeArea(safe);
    const Rect pixels = m_renderer.safeArea();
    const float ui = 1.0f / uiScale();
    m_touch->setScreen({pixels.x * ui, pixels.y * ui, pixels.w * ui, pixels.h * ui}, uiSize());
}

SDL_Event Game::inInterfacePixels(const SDL_Event& event) const {
    SDL_Event scaled = event;
    const float ui = 1.0f / uiScale();
    if (event.type == SDL_EVENT_MOUSE_MOTION) {
        scaled.motion.x *= ui;
        scaled.motion.y *= ui;
        scaled.motion.xrel *= ui;
        scaled.motion.yrel *= ui;
    } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
               event.type == SDL_EVENT_MOUSE_BUTTON_UP) {
        scaled.button.x *= ui;
        scaled.button.y *= ui;
    }
    return scaled;
}

bool Game::handleTouch(const SDL_Event& event) {
    if (!m_tools.empty()) {
        // The editor's panels follow the mouse that SDL makes of the first finger, and move it
        // into the scene view. So does the game inside it.
        return false;
    }
    switch (event.type) {
    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_MOTION:
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_CANCELED:
        break;
    case SDL_EVENT_MOUSE_MOTION:
        return event.motion.which == SDL_TOUCH_MOUSEID || config().touch;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        return event.button.which == SDL_TOUCH_MOUSEID || config().touch;
    default:
        return false;
    }
    m_input.handleEvent(event); // it notes which device is in use
    const Vec2 size = uiSize();
    const Vec2 at{event.tfinger.x * size.x, event.tfinger.y * size.y};
    const auto finger = static_cast<std::uint64_t>(event.tfinger.fingerID);
    if (event.type == SDL_EVENT_FINGER_DOWN) {
        m_touch->fingerDown(m_world, finger, at, m_wallTime);
    } else if (event.type == SDL_EVENT_FINGER_MOTION) {
        m_touch->fingerMove(m_world, finger, at, m_wallTime);
    } else if (event.type == SDL_EVENT_FINGER_UP) {
        m_touch->fingerUp(m_world, finger, at, m_wallTime);
    } else {
        m_touch->cancel(); // the system took the touch, for one of its own gestures
    }
    return true;
}

void Game::drawTouchControls() {
    if (!touchShown()) {
        return;
    }
    m_touch->draw(
        m_world, m_renderer, m_text.get(), &m_localization,
        [this](const std::string& path) { return m_textures->get(path); }, uiScale());
}

void Game::restoreTextures() {
    log::info("The graphics device was reset; loading textures again");
    if (m_textures) {
        m_textures->reloadAll();
    }
    if (m_text) {
        m_text->clearCache();
    }
    if (m_ui) {
        m_ui->releaseTextures();
    }
}

void Game::tellScripts(std::string_view method) {
    std::vector<Entity> listeners; // a script may create or destroy entities
    m_world.each<Script>([&](Entity e, Script&) { listeners.push_back(e); });
    for (const Entity e : listeners) {
        if (m_world.alive(e)) {
            m_scripts->send(e, method, std::vector<std::pair<std::string, std::string>>{});
        }
    }
}

void Game::onSuspend() {
    m_fingers.clear();
    m_touch->cancel();
    m_input.releaseAll();
    tellScripts("onSuspend");
}

void Game::onResume() {
    tellScripts("onResume");
}

} // namespace splitter
