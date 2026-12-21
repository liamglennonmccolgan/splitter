#include "splitter/platform/Input.hpp"

#include "json/Json.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>

namespace splitter {

namespace {

// clang-format off
constexpr std::array<std::string_view, static_cast<std::size_t>(Key::Count)> kKeyNames = {
    "Unknown",
    "A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M",
    "N", "O", "P", "Q", "R", "S", "T", "U", "V", "W", "X", "Y", "Z",
    "0", "1", "2", "3", "4", "5", "6", "7", "8", "9",
    "Space", "Enter", "Escape", "Tab", "Backspace",
    "Left", "Right", "Up", "Down",
    "LeftShift", "RightShift", "LeftCtrl", "RightCtrl", "LeftAlt", "RightAlt",
    "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12",
};

constexpr std::array<std::string_view, static_cast<std::size_t>(GamepadButton::Count)>
    kButtonNames = {
        "South", "East", "West", "North",
        "Back", "Guide", "Start",
        "LeftStick", "RightStick", "LeftShoulder", "RightShoulder",
        "DpadUp", "DpadDown", "DpadLeft", "DpadRight",
};

constexpr std::array<std::string_view, static_cast<std::size_t>(GamepadAxis::Count)> kAxisNames = {
    "LeftX", "LeftY", "RightX", "RightY", "LeftTrigger", "RightTrigger",
};
// clang-format on

constexpr std::array<std::string_view, static_cast<std::size_t>(MouseButton::Count)> kMouseNames = {
    "Left", "Right", "Middle", "X1", "X2",
};

template <typename Enum, std::size_t N>
std::optional<Enum> lookup(const std::array<std::string_view, N>& names, std::string_view name) {
    for (std::size_t i = 0; i < N; ++i) {
        if (names[i] == name) {
            return static_cast<Enum>(i);
        }
    }
    return std::nullopt;
}

Key keyFromScancode(SDL_Scancode code) {
    if (code >= SDL_SCANCODE_A && code <= SDL_SCANCODE_Z) {
        return static_cast<Key>(static_cast<int>(Key::A) + (code - SDL_SCANCODE_A));
    }
    if (code >= SDL_SCANCODE_1 && code <= SDL_SCANCODE_9) {
        return static_cast<Key>(static_cast<int>(Key::Num1) + (code - SDL_SCANCODE_1));
    }
    if (code >= SDL_SCANCODE_F1 && code <= SDL_SCANCODE_F12) {
        return static_cast<Key>(static_cast<int>(Key::F1) + (code - SDL_SCANCODE_F1));
    }
    switch (code) {
    case SDL_SCANCODE_0:
        return Key::Num0;
    case SDL_SCANCODE_SPACE:
        return Key::Space;
    case SDL_SCANCODE_RETURN:
        return Key::Enter;
    case SDL_SCANCODE_ESCAPE:
        return Key::Escape;
    case SDL_SCANCODE_TAB:
        return Key::Tab;
    case SDL_SCANCODE_BACKSPACE:
        return Key::Backspace;
    case SDL_SCANCODE_LEFT:
        return Key::Left;
    case SDL_SCANCODE_RIGHT:
        return Key::Right;
    case SDL_SCANCODE_UP:
        return Key::Up;
    case SDL_SCANCODE_DOWN:
        return Key::Down;
    case SDL_SCANCODE_LSHIFT:
        return Key::LeftShift;
    case SDL_SCANCODE_RSHIFT:
        return Key::RightShift;
    case SDL_SCANCODE_LCTRL:
        return Key::LeftCtrl;
    case SDL_SCANCODE_RCTRL:
        return Key::RightCtrl;
    case SDL_SCANCODE_LALT:
        return Key::LeftAlt;
    case SDL_SCANCODE_RALT:
        return Key::RightAlt;
    default:
        return Key::Unknown;
    }
}

std::optional<GamepadButton> buttonFromSdl(Uint8 button) {
    switch (button) {
    case SDL_GAMEPAD_BUTTON_SOUTH:
        return GamepadButton::South;
    case SDL_GAMEPAD_BUTTON_EAST:
        return GamepadButton::East;
    case SDL_GAMEPAD_BUTTON_WEST:
        return GamepadButton::West;
    case SDL_GAMEPAD_BUTTON_NORTH:
        return GamepadButton::North;
    case SDL_GAMEPAD_BUTTON_BACK:
        return GamepadButton::Back;
    case SDL_GAMEPAD_BUTTON_GUIDE:
        return GamepadButton::Guide;
    case SDL_GAMEPAD_BUTTON_START:
        return GamepadButton::Start;
    case SDL_GAMEPAD_BUTTON_LEFT_STICK:
        return GamepadButton::LeftStick;
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK:
        return GamepadButton::RightStick;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
        return GamepadButton::LeftShoulder;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
        return GamepadButton::RightShoulder;
    case SDL_GAMEPAD_BUTTON_DPAD_UP:
        return GamepadButton::DpadUp;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
        return GamepadButton::DpadDown;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
        return GamepadButton::DpadLeft;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
        return GamepadButton::DpadRight;
    default:
        return std::nullopt;
    }
}

std::optional<GamepadAxis> axisFromSdl(Uint8 axis) {
    switch (axis) {
    case SDL_GAMEPAD_AXIS_LEFTX:
        return GamepadAxis::LeftX;
    case SDL_GAMEPAD_AXIS_LEFTY:
        return GamepadAxis::LeftY;
    case SDL_GAMEPAD_AXIS_RIGHTX:
        return GamepadAxis::RightX;
    case SDL_GAMEPAD_AXIS_RIGHTY:
        return GamepadAxis::RightY;
    case SDL_GAMEPAD_AXIS_LEFT_TRIGGER:
        return GamepadAxis::LeftTrigger;
    case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER:
        return GamepadAxis::RightTrigger;
    default:
        return std::nullopt;
    }
}

template <typename Enum> std::size_t idx(Enum e) {
    return static_cast<std::size_t>(e);
}

} // namespace

std::string_view keyName(Key key) {
    return kKeyNames[idx(key)];
}
std::optional<Key> keyFromName(std::string_view name) {
    return lookup<Key>(kKeyNames, name);
}
std::string_view gamepadButtonName(GamepadButton b) {
    return kButtonNames[idx(b)];
}
std::optional<GamepadButton> gamepadButtonFromName(std::string_view name) {
    return lookup<GamepadButton>(kButtonNames, name);
}
std::string_view gamepadAxisName(GamepadAxis a) {
    return kAxisNames[idx(a)];
}
std::optional<GamepadAxis> gamepadAxisFromName(std::string_view name) {
    return lookup<GamepadAxis>(kAxisNames, name);
}
std::string_view mouseButtonName(MouseButton b) {
    return kMouseNames[idx(b)];
}
std::optional<MouseButton> mouseButtonFromName(std::string_view name) {
    return lookup<MouseButton>(kMouseNames, name);
}

// --- InputBinding ------------------------------------------------------------

std::optional<InputBinding> InputBinding::parse(std::string_view text) {
    const auto colon = text.find(':');
    if (colon == std::string_view::npos) {
        return std::nullopt;
    }
    const std::string_view device = text.substr(0, colon);
    std::string_view name = text.substr(colon + 1);
    InputBinding binding;
    if (device == "Key") {
        const auto key = keyFromName(name);
        if (!key || *key == Key::Unknown) {
            return std::nullopt;
        }
        binding.kind = Kind::Key;
        binding.key = *key;
        return binding;
    }
    if (device == "Pad") {
        const auto button = gamepadButtonFromName(name);
        if (!button) {
            return std::nullopt;
        }
        binding.kind = Kind::Button;
        binding.button = *button;
        return binding;
    }
    if (device == "Mouse") {
        const auto button = mouseButtonFromName(name);
        if (!button) {
            return std::nullopt;
        }
        binding.kind = Kind::Mouse;
        binding.mouse = *button;
        return binding;
    }
    if (device == "Axis" && !name.empty()) {
        const char sign = name.back();
        if (sign != '+' && sign != '-') {
            return std::nullopt;
        }
        name.remove_suffix(1);
        const auto axis = gamepadAxisFromName(name);
        if (!axis) {
            return std::nullopt;
        }
        binding.kind = Kind::Axis;
        binding.axis = *axis;
        binding.direction = sign == '+' ? 1.0f : -1.0f;
        return binding;
    }
    return std::nullopt;
}

std::string InputBinding::toString() const {
    switch (kind) {
    case Kind::Key:
        return "Key:" + std::string(keyName(key));
    case Kind::Button:
        return "Pad:" + std::string(gamepadButtonName(button));
    case Kind::Axis:
        return "Axis:" + std::string(gamepadAxisName(axis)) + (direction > 0 ? "+" : "-");
    case Kind::Mouse:
        return "Mouse:" + std::string(mouseButtonName(mouse));
    }
    return {};
}

// --- ActionMap -----------------------------------------------------------------

std::optional<ActionMap> ActionMap::fromJson(std::string_view text, std::string* error) {
    auto fail = [&](std::string message) -> std::optional<ActionMap> {
        if (error != nullptr) {
            *error = std::move(message);
        }
        return std::nullopt;
    };
    const auto doc = json::parse(text, error);
    if (!doc) {
        return std::nullopt;
    }
    const auto actions = doc->find("actions");
    if (!doc->is_object() || actions == doc->end() || !actions->is_object()) {
        return fail("input map needs an \"actions\" object");
    }
    ActionMap map;
    for (const auto& [action, list] : actions->items()) {
        if (!list.is_array()) {
            return fail("action '" + action + "' must be a list of bindings");
        }
        auto& bindings = map.actions[action];
        for (const auto& entry : list) {
            if (!entry.is_string()) {
                return fail("action '" + action + "' has a binding that is not a string");
            }
            const auto& textValue = entry.get_ref<const std::string&>();
            const auto binding = InputBinding::parse(textValue);
            if (!binding) {
                return fail("action '" + action + "': unknown binding '" + textValue + "'");
            }
            bindings.push_back(*binding);
        }
    }
    return map;
}

// --- Input -----------------------------------------------------------------------

void Input::apply(ButtonState& state, bool down) {
    if (down && !state.down) {
        state.pressed = true;
    } else if (!down && state.down) {
        state.released = true;
    }
    state.down = down;
}

void Input::setKey(Key key, bool down) {
    if (key != Key::Unknown && key != Key::Count) {
        apply(m_keys[idx(key)], down);
    }
}

void Input::setButton(GamepadButton button, bool down) {
    if (button != GamepadButton::Count) {
        apply(m_buttons[idx(button)], down);
    }
}

void Input::setAxis(GamepadAxis axis, float value) {
    if (axis != GamepadAxis::Count) {
        m_axes[idx(axis)] = std::clamp(value, -1.0f, 1.0f);
    }
}

void Input::setMouseButton(MouseButton button, bool down) {
    if (button != MouseButton::Count) {
        apply(m_mouse[idx(button)], down);
    }
}

void Input::setMousePosition(Vec2 pixels) {
    m_mousePosition = pixels;
}

void Input::addMouseMotion(Vec2 pixels) {
    m_mouseDelta += pixels;
}

void Input::addWheel(float amount) {
    m_wheel += amount;
}

void Input::endStep() {
    for (auto& state : m_keys) {
        state.pressed = state.released = false;
    }
    for (auto& state : m_buttons) {
        state.pressed = state.released = false;
    }
    for (auto& state : m_mouse) {
        state.pressed = state.released = false;
    }
    m_mouseDelta = {};
    m_wheel = 0.0f;
}

void Input::releaseAll() {
    for (auto& state : m_keys) {
        apply(state, false);
    }
    for (auto& state : m_buttons) {
        apply(state, false);
    }
    for (auto& state : m_mouse) {
        apply(state, false);
    }
    m_axes.fill(0.0f);
}

bool Input::handleEvent(const SDL_Event& event) {
    switch (event.type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        if (!event.key.repeat) {
            setKey(keyFromScancode(event.key.scancode), event.type == SDL_EVENT_KEY_DOWN);
        }
        return true;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        if (const auto button = buttonFromSdl(event.gbutton.button)) {
            setButton(*button, event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN);
        }
        return true;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if (const auto axis = axisFromSdl(event.gaxis.axis)) {
            setAxis(*axis, static_cast<float>(event.gaxis.value) / 32767.0f);
        }
        return true;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        // SDL numbers the middle button before the right button.
        if (event.button.button >= SDL_BUTTON_LEFT && event.button.button <= SDL_BUTTON_X2) {
            constexpr MouseButton buttons[] = {MouseButton::Left, MouseButton::Middle,
                                               MouseButton::Right, MouseButton::X1,
                                               MouseButton::X2};
            setMouseButton(buttons[event.button.button - SDL_BUTTON_LEFT],
                           event.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
        }
        setMousePosition({event.button.x, event.button.y});
        return true;
    case SDL_EVENT_MOUSE_MOTION:
        // Only motion counts as entering: some platforms (browsers) report the
        // window as entered at startup before the pointer position is known.
        m_pointerInside = true;
        setMousePosition({event.motion.x, event.motion.y});
        addMouseMotion({event.motion.xrel, event.motion.yrel});
        return true;
    case SDL_EVENT_MOUSE_WHEEL:
        addWheel(event.wheel.y);
        return true;
    case SDL_EVENT_GAMEPAD_ADDED:
        // Opening the gamepad is what makes SDL send its button and axis events.
        SDL_OpenGamepad(event.gdevice.which);
        return true;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        releaseAll();
        return false;
    case SDL_EVENT_WINDOW_MOUSE_LEAVE:
        m_pointerInside = false;
        return false;
    default:
        return false;
    }
}

bool Input::keyDown(Key key) const {
    return m_keys[idx(key)].down;
}
bool Input::keyPressed(Key key) const {
    return m_keys[idx(key)].pressed;
}
bool Input::buttonDown(GamepadButton button) const {
    return m_buttons[idx(button)].down;
}
float Input::axis(GamepadAxis a) const {
    return m_axes[idx(a)];
}
bool Input::mouseDown(MouseButton button) const {
    return m_mouse[idx(button)].down;
}
bool Input::mousePressed(MouseButton button) const {
    return m_mouse[idx(button)].pressed;
}
bool Input::mouseReleased(MouseButton button) const {
    return m_mouse[idx(button)].released;
}

const std::vector<InputBinding>* Input::bindings(std::string_view action) const {
    const auto it = m_map.actions.find(action);
    return it == m_map.actions.end() ? nullptr : &it->second;
}

float Input::bindingValue(const InputBinding& binding) const {
    switch (binding.kind) {
    case InputBinding::Kind::Key:
        return keyDown(binding.key) ? 1.0f : 0.0f;
    case InputBinding::Kind::Button:
        return buttonDown(binding.button) ? 1.0f : 0.0f;
    case InputBinding::Kind::Mouse:
        return mouseDown(binding.mouse) ? 1.0f : 0.0f;
    case InputBinding::Kind::Axis: {
        const float v = axis(binding.axis) * binding.direction;
        if (v < deadZone) {
            return 0.0f;
        }
        return (v - deadZone) / (1.0f - deadZone);
    }
    }
    return 0.0f;
}

bool Input::actionDown(std::string_view action) const {
    const auto* list = bindings(action);
    if (list == nullptr) {
        return false;
    }
    return std::any_of(list->begin(), list->end(),
                       [&](const InputBinding& b) { return bindingValue(b) > 0.5f; });
}

bool Input::actionPressed(std::string_view action) const {
    const auto* list = bindings(action);
    if (list == nullptr) {
        return false;
    }
    return std::any_of(list->begin(), list->end(), [&](const InputBinding& b) {
        return (b.kind == InputBinding::Kind::Key && m_keys[idx(b.key)].pressed) ||
               (b.kind == InputBinding::Kind::Button && m_buttons[idx(b.button)].pressed) ||
               (b.kind == InputBinding::Kind::Mouse && m_mouse[idx(b.mouse)].pressed);
    });
}

bool Input::actionReleased(std::string_view action) const {
    const auto* list = bindings(action);
    if (list == nullptr) {
        return false;
    }
    return std::any_of(list->begin(), list->end(), [&](const InputBinding& b) {
        return (b.kind == InputBinding::Kind::Key && m_keys[idx(b.key)].released) ||
               (b.kind == InputBinding::Kind::Button && m_buttons[idx(b.button)].released) ||
               (b.kind == InputBinding::Kind::Mouse && m_mouse[idx(b.mouse)].released);
    });
}

float Input::actionAxis(std::string_view negative, std::string_view positive) const {
    auto strength = [&](std::string_view action) {
        float best = 0.0f;
        if (const auto* list = bindings(action)) {
            for (const auto& b : *list) {
                best = std::max(best, bindingValue(b));
            }
        }
        return best;
    };
    return std::clamp(strength(positive) - strength(negative), -1.0f, 1.0f);
}

} // namespace splitter
