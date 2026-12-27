#include "splitter/platform/Input.hpp"

#include "platform/Scancodes.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>

namespace splitter {

namespace {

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

bool isWheel(MouseButton button) {
    return button == MouseButton::WheelUp || button == MouseButton::WheelDown;
}

} // namespace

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
        if (down && !m_keys[idx(key)].down &&
            capture({.kind = InputBinding::Kind::Key, .key = key})) {
            return;
        }
        apply(m_keys[idx(key)], down);
    }
}

void Input::setButton(GamepadButton button, bool down) {
    if (button != GamepadButton::Count) {
        if (down && !m_buttons[idx(button)].down &&
            capture({.kind = InputBinding::Kind::Button, .button = button})) {
            return;
        }
        apply(m_buttons[idx(button)], down);
    }
}

void Input::setAxis(GamepadAxis axis, float value) {
    if (axis == GamepadAxis::Count) {
        return;
    }
    AxisState& state = m_axes[idx(axis)];
    if (state.swallowed) {
        // The push that was captured does nothing until the stick is let go.
        if (std::abs(value) >= deadZone) {
            return;
        }
        state.swallowed = false;
    }
    value = std::clamp(value, -1.0f, 1.0f);
    for (const float direction : {-1.0f, 1.0f}) {
        // Pressed past half way, released a little below it, so a stick held
        // near the threshold does not flicker.
        ButtonState& side = direction > 0 ? state.positive : state.negative;
        const float strength = axisStrength(value * direction);
        const bool down = strength > (side.down ? 0.4f : 0.5f);
        if (down && !side.down &&
            capture({.kind = InputBinding::Kind::Axis, .axis = axis, .direction = direction})) {
            apply(state.negative, false);
            apply(state.positive, false);
            state.value = 0.0f;
            state.swallowed = true;
            return;
        }
        apply(side, down);
    }
    state.value = value;
}

void Input::setMouseButton(MouseButton button, bool down) {
    if (button != MouseButton::Count) {
        if (down && !m_mouse[idx(button)].down &&
            capture({.kind = InputBinding::Kind::Mouse, .mouse = button})) {
            return;
        }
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
    if (amount != 0.0f) {
        const MouseButton notch = amount > 0 ? MouseButton::WheelUp : MouseButton::WheelDown;
        if (capture({.kind = InputBinding::Kind::Mouse, .mouse = notch})) {
            return;
        }
        // A notch is a press and a release in one step.
        ButtonState& state = m_mouse[idx(notch)];
        state.pressed = state.released = true;
    }
    m_wheel += amount;
}

void Input::addPinch(float notches) {
    m_wheel += notches;
    m_pinched += notches;
    for (; std::abs(m_pinched) >= 1.0f; m_pinched -= std::copysign(1.0f, m_pinched)) {
        ButtonState& state =
            m_mouse[idx(m_pinched > 0 ? MouseButton::WheelUp : MouseButton::WheelDown)];
        state.pressed = state.released = true;
    }
}

void Input::setAction(std::string_view action, float strength) {
    auto it = m_setActions.find(action);
    if (it == m_setActions.end()) {
        if (strength <= 0.0f) {
            return;
        }
        it = m_setActions.emplace(std::string(action), SetAction{}).first;
    }
    SetAction& set = it->second;
    set.strength = std::clamp(strength, 0.0f, 1.0f);
    apply(set.state, set.strength > (set.state.down ? 0.4f : 0.5f)); // like a stick, see setAxis
}

const Input::SetAction* Input::setActionState(std::string_view action) const {
    const auto it = m_setActions.find(action);
    return it == m_setActions.end() ? nullptr : &it->second;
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
    for (auto& state : m_axes) {
        state.positive.pressed = state.positive.released = false;
        state.negative.pressed = state.negative.released = false;
    }
    for (auto& [action, set] : m_setActions) {
        set.state.pressed = set.state.released = false;
    }
    m_mouseDelta = {};
    m_wheel = 0.0f;
    m_pan = {};
    m_twist = 0.0f;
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
    for (auto& state : m_axes) {
        apply(state.positive, false);
        apply(state.negative, false);
        state.value = 0.0f;
    }
    for (auto& [action, set] : m_setActions) {
        apply(set.state, false);
        set.strength = 0.0f;
    }
}

// --- Rebinding -------------------------------------------------------------------

void Input::beginCapture(CaptureDevices devices) {
    m_capture = devices;
    m_captured.reset();
}

void Input::cancelCapture() {
    m_capture.reset();
    m_captured.reset();
}

std::optional<InputBinding> Input::takeCaptured() {
    return std::exchange(m_captured, std::nullopt);
}

bool Input::accepts(InputBinding::Kind kind) const {
    if (!m_capture) {
        return false;
    }
    switch (kind) {
    case InputBinding::Kind::Key:
        return m_capture->keyboard;
    case InputBinding::Kind::Mouse:
        return m_capture->mouse;
    case InputBinding::Kind::Button:
    case InputBinding::Kind::Axis:
        return m_capture->gamepad;
    }
    return false;
}

bool Input::capture(const InputBinding& binding) {
    if (!accepts(binding.kind)) {
        return false;
    }
    m_capture.reset();
    m_captured = binding;
    return true;
}

bool Input::wantsForCapture(const SDL_Event& event) const {
    switch (event.type) {
    case SDL_EVENT_KEY_DOWN:
        return accepts(InputBinding::Kind::Key);
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_WHEEL:
        return accepts(InputBinding::Kind::Mouse);
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        return accepts(InputBinding::Kind::Button);
    default:
        return false;
    }
}

void Input::setActionMap(ActionMap map) {
    m_defaults = map;
    m_map = std::move(map);
}

bool Input::setBindings(std::string_view action, std::vector<InputBinding> bindings) {
    const auto it = m_map.actions.find(action);
    if (it == m_map.actions.end()) {
        return false;
    }
    it->second = std::move(bindings);
    return true;
}

void Input::resetBindings() {
    m_map = m_defaults;
}

bool Input::resetBindings(std::string_view action) {
    const auto it = m_defaults.actions.find(action);
    return it != m_defaults.actions.end() && setBindings(action, it->second);
}

ActionMap Input::changedBindings() const {
    ActionMap changed;
    for (const auto& [action, bindings] : m_map.actions) {
        if (bindings != m_defaults.actions.at(action)) {
            changed.actions[action] = bindings;
        }
    }
    return changed;
}

void Input::applyBindings(const ActionMap& changes) {
    for (const auto& [action, bindings] : changes.actions) {
        setBindings(action, bindings); // actions the game no longer has are skipped
    }
}

void Input::noteDevice(const SDL_Event& event) {
    switch (event.type) {
    case SDL_EVENT_KEY_DOWN:
        // A phone's Back button and volume keys arrive as keys too.
        if (event.key.scancode != SDL_SCANCODE_AC_BACK &&
            keyFromScancode(event.key.scancode) != Key::Unknown) {
            m_device = InputDevice::Keyboard;
        }
        break;
    case SDL_EVENT_MOUSE_MOTION:
        m_device =
            event.motion.which == SDL_TOUCH_MOUSEID ? InputDevice::Touch : InputDevice::Keyboard;
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        m_device = InputDevice::Keyboard;
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        m_device =
            event.button.which == SDL_TOUCH_MOUSEID ? InputDevice::Touch : InputDevice::Keyboard;
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        m_device = InputDevice::Gamepad;
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if (std::abs(static_cast<float>(event.gaxis.value) / 32767.0f) > 0.5f) {
            m_device = InputDevice::Gamepad; // more than a stick at rest drifts
        }
        break;
    case SDL_EVENT_FINGER_DOWN:
        m_device = InputDevice::Touch;
        break;
    default:
        break;
    }
}

bool Input::handleEvent(const SDL_Event& event) {
    noteDevice(event);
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
    return m_axes[idx(a)].value;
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

float Input::axisStrength(float value) const {
    return value < deadZone ? 0.0f : (value - deadZone) / (1.0f - deadZone);
}

const Input::ButtonState& Input::axisSide(const InputBinding& binding) const {
    const AxisState& state = m_axes[idx(binding.axis)];
    return binding.direction > 0 ? state.positive : state.negative;
}

float Input::bindingValue(const InputBinding& binding) const {
    switch (binding.kind) {
    case InputBinding::Kind::Key:
        return keyDown(binding.key) ? 1.0f : 0.0f;
    case InputBinding::Kind::Button:
        return buttonDown(binding.button) ? 1.0f : 0.0f;
    case InputBinding::Kind::Mouse:
        // A wheel notch has no "held" state; it counts as down for its step.
        return mouseDown(binding.mouse) || (isWheel(binding.mouse) && mousePressed(binding.mouse))
                   ? 1.0f
                   : 0.0f;
    case InputBinding::Kind::Axis:
        return axisStrength(axis(binding.axis) * binding.direction);
    }
    return 0.0f;
}

bool Input::actionDown(std::string_view action) const {
    if (const SetAction* set = setActionState(action); set != nullptr && set->state.down) {
        return true;
    }
    const auto* list = bindings(action);
    if (list == nullptr) {
        return false;
    }
    return std::any_of(list->begin(), list->end(), [&](const InputBinding& b) {
        return b.kind == InputBinding::Kind::Axis ? axisSide(b).down : bindingValue(b) > 0.5f;
    });
}

bool Input::actionPressed(std::string_view action) const {
    if (const SetAction* set = setActionState(action); set != nullptr && set->state.pressed) {
        return true;
    }
    const auto* list = bindings(action);
    if (list == nullptr) {
        return false;
    }
    return std::any_of(list->begin(), list->end(), [&](const InputBinding& b) {
        return (b.kind == InputBinding::Kind::Key && m_keys[idx(b.key)].pressed) ||
               (b.kind == InputBinding::Kind::Button && m_buttons[idx(b.button)].pressed) ||
               (b.kind == InputBinding::Kind::Mouse && m_mouse[idx(b.mouse)].pressed) ||
               (b.kind == InputBinding::Kind::Axis && axisSide(b).pressed);
    });
}

bool Input::actionReleased(std::string_view action) const {
    if (const SetAction* set = setActionState(action); set != nullptr && set->state.released) {
        return true;
    }
    const auto* list = bindings(action);
    if (list == nullptr) {
        return false;
    }
    return std::any_of(list->begin(), list->end(), [&](const InputBinding& b) {
        return (b.kind == InputBinding::Kind::Key && m_keys[idx(b.key)].released) ||
               (b.kind == InputBinding::Kind::Button && m_buttons[idx(b.button)].released) ||
               (b.kind == InputBinding::Kind::Mouse && m_mouse[idx(b.mouse)].released) ||
               (b.kind == InputBinding::Kind::Axis && axisSide(b).released);
    });
}

float Input::actionAxis(std::string_view negative, std::string_view positive) const {
    auto strength = [&](std::string_view action) {
        const SetAction* set = setActionState(action);
        float best = set != nullptr ? set->strength : 0.0f;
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
