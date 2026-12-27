// Names, text forms, and player-facing labels of keys, buttons, and axes, and
// the action maps built from them. Input.cpp holds the live state.
#include "platform/Scancodes.hpp"
#include "splitter/platform/Input.hpp"

#include "json/Json.hpp"

#include <SDL3/SDL.h>

#include <algorithm>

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
    "Minus", "Equals", "LeftBracket", "RightBracket", "Backslash", "Semicolon", "Apostrophe",
    "Grave", "Comma", "Period", "Slash", "IntlBackslash", "CapsLock",
    "Insert", "Delete", "Home", "End", "PageUp", "PageDown",
    "Numpad0", "Numpad1", "Numpad2", "Numpad3", "Numpad4",
    "Numpad5", "Numpad6", "Numpad7", "Numpad8", "Numpad9",
    "NumpadAdd", "NumpadSubtract", "NumpadMultiply", "NumpadDivide", "NumpadEnter",
    "NumpadDecimal",
};

/// Physical key positions, in the order of Key.
constexpr std::array<SDL_Scancode, static_cast<std::size_t>(Key::Count)> kScancodes = {
    SDL_SCANCODE_UNKNOWN,
    SDL_SCANCODE_A, SDL_SCANCODE_B, SDL_SCANCODE_C, SDL_SCANCODE_D, SDL_SCANCODE_E, SDL_SCANCODE_F, SDL_SCANCODE_G,
    SDL_SCANCODE_H, SDL_SCANCODE_I, SDL_SCANCODE_J, SDL_SCANCODE_K, SDL_SCANCODE_L, SDL_SCANCODE_M, SDL_SCANCODE_N,
    SDL_SCANCODE_O, SDL_SCANCODE_P, SDL_SCANCODE_Q, SDL_SCANCODE_R, SDL_SCANCODE_S, SDL_SCANCODE_T, SDL_SCANCODE_U,
    SDL_SCANCODE_V, SDL_SCANCODE_W, SDL_SCANCODE_X, SDL_SCANCODE_Y, SDL_SCANCODE_Z,
    SDL_SCANCODE_0, SDL_SCANCODE_1, SDL_SCANCODE_2, SDL_SCANCODE_3, SDL_SCANCODE_4,
    SDL_SCANCODE_5, SDL_SCANCODE_6, SDL_SCANCODE_7, SDL_SCANCODE_8, SDL_SCANCODE_9,
    SDL_SCANCODE_SPACE, SDL_SCANCODE_RETURN, SDL_SCANCODE_ESCAPE, SDL_SCANCODE_TAB,
    SDL_SCANCODE_BACKSPACE,
    SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT, SDL_SCANCODE_UP, SDL_SCANCODE_DOWN,
    SDL_SCANCODE_LSHIFT, SDL_SCANCODE_RSHIFT, SDL_SCANCODE_LCTRL, SDL_SCANCODE_RCTRL,
    SDL_SCANCODE_LALT, SDL_SCANCODE_RALT,
    SDL_SCANCODE_F1, SDL_SCANCODE_F2, SDL_SCANCODE_F3, SDL_SCANCODE_F4, SDL_SCANCODE_F5,
    SDL_SCANCODE_F6, SDL_SCANCODE_F7, SDL_SCANCODE_F8, SDL_SCANCODE_F9, SDL_SCANCODE_F10,
    SDL_SCANCODE_F11, SDL_SCANCODE_F12,
    SDL_SCANCODE_MINUS, SDL_SCANCODE_EQUALS, SDL_SCANCODE_LEFTBRACKET, SDL_SCANCODE_RIGHTBRACKET,
    SDL_SCANCODE_BACKSLASH, SDL_SCANCODE_SEMICOLON, SDL_SCANCODE_APOSTROPHE, SDL_SCANCODE_GRAVE,
    SDL_SCANCODE_COMMA, SDL_SCANCODE_PERIOD, SDL_SCANCODE_SLASH, SDL_SCANCODE_NONUSBACKSLASH,
    SDL_SCANCODE_CAPSLOCK,
    SDL_SCANCODE_INSERT, SDL_SCANCODE_DELETE, SDL_SCANCODE_HOME, SDL_SCANCODE_END,
    SDL_SCANCODE_PAGEUP, SDL_SCANCODE_PAGEDOWN,
    SDL_SCANCODE_KP_0, SDL_SCANCODE_KP_1, SDL_SCANCODE_KP_2, SDL_SCANCODE_KP_3,
    SDL_SCANCODE_KP_4, SDL_SCANCODE_KP_5, SDL_SCANCODE_KP_6, SDL_SCANCODE_KP_7,
    SDL_SCANCODE_KP_8, SDL_SCANCODE_KP_9,
    SDL_SCANCODE_KP_PLUS, SDL_SCANCODE_KP_MINUS, SDL_SCANCODE_KP_MULTIPLY,
    SDL_SCANCODE_KP_DIVIDE, SDL_SCANCODE_KP_ENTER, SDL_SCANCODE_KP_PERIOD,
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
    "Left", "Right", "Middle", "X1", "X2", "WheelUp", "WheelDown",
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

template <typename Enum> std::size_t idx(Enum e) {
    return static_cast<std::size_t>(e);
}

} // namespace

Key keyFromScancode(int code) {
    if (code == SDL_SCANCODE_AC_BACK) {
        return Key::Escape; // Android's Back button leaves menus, like Escape does elsewhere
    }
    const auto it = std::find(kScancodes.begin(), kScancodes.end(), code);
    return it == kScancodes.end() ? Key::Unknown : static_cast<Key>(it - kScancodes.begin());
}

std::string_view inputDeviceName(InputDevice device) {
    switch (device) {
    case InputDevice::Keyboard:
        return "keyboard";
    case InputDevice::Gamepad:
        return "gamepad";
    case InputDevice::Touch:
        return "touch";
    }
    return "";
}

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

// --- Labels for players --------------------------------------------------------

namespace {

/// The name printed on the connected gamepad's face button, or null.
const char* faceButtonLabel(GamepadButton button) {
    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    SDL_Gamepad* pad = ids != nullptr && count > 0 ? SDL_GetGamepadFromID(ids[0]) : nullptr;
    SDL_free(ids);
    if (pad == nullptr) {
        return nullptr;
    }
    constexpr SDL_GamepadButton kFace[] = {SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST,
                                           SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH};
    switch (SDL_GetGamepadButtonLabel(pad, kFace[idx(button)])) {
    case SDL_GAMEPAD_BUTTON_LABEL_A:
        return "A";
    case SDL_GAMEPAD_BUTTON_LABEL_B:
        return "B";
    case SDL_GAMEPAD_BUTTON_LABEL_X:
        return "X";
    case SDL_GAMEPAD_BUTTON_LABEL_Y:
        return "Y";
    case SDL_GAMEPAD_BUTTON_LABEL_CROSS:
        return "Cross";
    case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE:
        return "Circle";
    case SDL_GAMEPAD_BUTTON_LABEL_SQUARE:
        return "Square";
    case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE:
        return "Triangle";
    default:
        return nullptr;
    }
}

std::string buttonLabel(GamepadButton button) {
    constexpr std::array<std::string_view, static_cast<std::size_t>(GamepadButton::Count)> labels =
        {"Bottom button",  "Right button", "Left button",      "Top button",        "Back",
         "Guide",          "Start",        "Left stick press", "Right stick press", "Left shoulder",
         "Right shoulder", "D-pad up",     "D-pad down",       "D-pad left",        "D-pad right"};
    if (idx(button) <= idx(GamepadButton::North)) {
        if (const char* name = faceButtonLabel(button)) {
            return name;
        }
    }
    return std::string(labels[idx(button)]);
}

std::string axisLabel(GamepadAxis axis, bool positive) {
    switch (axis) {
    case GamepadAxis::LeftX:
        return positive ? "Left stick right" : "Left stick left";
    case GamepadAxis::LeftY:
        return positive ? "Left stick down" : "Left stick up";
    case GamepadAxis::RightX:
        return positive ? "Right stick right" : "Right stick left";
    case GamepadAxis::RightY:
        return positive ? "Right stick down" : "Right stick up";
    case GamepadAxis::LeftTrigger:
        return "Left trigger";
    case GamepadAxis::RightTrigger:
        return "Right trigger";
    case GamepadAxis::Count:
        break;
    }
    return {};
}

} // namespace

std::string InputBinding::label() const {
    switch (kind) {
    case Kind::Key: {
        const SDL_Keycode code = SDL_GetKeyFromScancode(kScancodes[idx(key)], SDL_KMOD_NONE, false);
        const char* name = SDL_GetKeyName(code);
        return name != nullptr && *name != '\0' ? name : std::string(keyName(key));
    }
    case Kind::Button:
        return buttonLabel(button);
    case Kind::Axis:
        return axisLabel(axis, direction > 0);
    case Kind::Mouse: {
        constexpr std::array<std::string_view, static_cast<std::size_t>(MouseButton::Count)>
            labels = {"Left click",     "Right click",    "Middle click",    "Mouse button 4",
                      "Mouse button 5", "Mouse wheel up", "Mouse wheel down"};
        return std::string(labels[idx(mouse)]);
    }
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

std::string ActionMap::toJson() const {
    json::Value list = json::Value::object();
    for (const auto& [action, bindings] : actions) {
        json::Value names = json::Value::array();
        for (const InputBinding& binding : bindings) {
            names.push_back(binding.toString());
        }
        list[action] = std::move(names);
    }
    return json::write(json::Value{{"actions", std::move(list)}});
}

std::vector<std::string> ActionMap::usedBy(const InputBinding& binding) const {
    std::vector<std::string> names;
    for (const auto& [action, bindings] : actions) {
        if (std::find(bindings.begin(), bindings.end(), binding) != bindings.end()) {
            names.push_back(action);
        }
    }
    return names;
}

} // namespace splitter
