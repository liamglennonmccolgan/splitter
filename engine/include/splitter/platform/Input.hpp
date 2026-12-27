#pragma once

#include "splitter/core/Math.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

union SDL_Event;

namespace splitter {

/// Physical keyboard keys, by position on a US layout (so WASD stays WASD on
/// AZERTY keyboards). Extend as games need more.
// clang-format off
enum class Key : std::uint8_t {
    Unknown,
    A, B, C, D, E, F, G, H, I, J, K, L, M, N, O, P, Q, R, S, T, U, V, W, X, Y, Z,
    Num0, Num1, Num2, Num3, Num4, Num5, Num6, Num7, Num8, Num9,
    Space, Enter, Escape, Tab, Backspace,
    Left, Right, Up, Down,
    LeftShift, RightShift, LeftCtrl, RightCtrl, LeftAlt, RightAlt,
    F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12,
    Minus, Equals, LeftBracket, RightBracket, Backslash, Semicolon, Apostrophe,
    Grave, Comma, Period, Slash, IntlBackslash, CapsLock,
    Insert, Delete, Home, End, PageUp, PageDown,
    Numpad0, Numpad1, Numpad2, Numpad3, Numpad4,
    Numpad5, Numpad6, Numpad7, Numpad8, Numpad9,
    NumpadAdd, NumpadSubtract, NumpadMultiply, NumpadDivide, NumpadEnter, NumpadDecimal,
    Count
};

/// Gamepad buttons by position (South is A on Xbox, Cross on PlayStation).
enum class GamepadButton : std::uint8_t {
    South, East, West, North,
    Back, Guide, Start,
    LeftStick, RightStick, LeftShoulder, RightShoulder,
    DpadUp, DpadDown, DpadLeft, DpadRight,
    Count
};

/// Mouse buttons. Bind them as "Mouse:Left", "Mouse:Right", and so on. The
/// wheel directions act as buttons that are pressed for one step per notch.
enum class MouseButton : std::uint8_t { Left, Right, Middle, X1, X2, WheelUp, WheelDown, Count };

enum class GamepadAxis : std::uint8_t {
    LeftX, LeftY, RightX, RightY, LeftTrigger, RightTrigger,
    Count
};
// clang-format on

/// Name used in input map files ("Space", "A", "Left"). Round-trips with keyFromName.
std::string_view keyName(Key key);
std::optional<Key> keyFromName(std::string_view name);
std::string_view gamepadButtonName(GamepadButton button);
std::optional<GamepadButton> gamepadButtonFromName(std::string_view name);
std::string_view gamepadAxisName(GamepadAxis axis);
std::string_view mouseButtonName(MouseButton button);
std::optional<MouseButton> mouseButtonFromName(std::string_view name);
std::optional<GamepadAxis> gamepadAxisFromName(std::string_view name);

/// One physical input that can trigger an action.
struct InputBinding {
    enum class Kind : std::uint8_t { Key, Button, Axis, Mouse };
    Kind kind = Kind::Key;
    Key key = Key::Unknown;
    GamepadButton button = GamepadButton::South;
    MouseButton mouse = MouseButton::Left;
    GamepadAxis axis = GamepadAxis::LeftX;
    /// For axis bindings: +1 triggers on positive deflection, -1 on negative.
    float direction = 1.0f;

    /// Parses "Key:Space", "Pad:South", "Mouse:Left", or "Axis:LeftX+" / "Axis:LeftX-".
    static std::optional<InputBinding> parse(std::string_view text);
    [[nodiscard]] std::string toString() const;
    /// Text to show a player, such as "Left Shift", "Left stick up", or "Cross".
    /// Keys use the player's keyboard layout (Key:W reads "Z" on AZERTY), and
    /// face buttons what is printed on the connected gamepad.
    [[nodiscard]] std::string label() const;
    bool operator==(const InputBinding&) const = default;
};

/// Named actions ("jump", "left") mapped to bindings. Games query actions,
/// never raw keys, so players and data files can rebind everything.
struct ActionMap {
    std::map<std::string, std::vector<InputBinding>, std::less<>> actions;

    /// Loads `{"actions": {"jump": ["Key:Space", "Pad:South"], ...}}`.
    /// Returns nullopt and fills `error` if the text is invalid.
    static std::optional<ActionMap> fromJson(std::string_view json, std::string* error = nullptr);
    /// The same format fromJson reads.
    [[nodiscard]] std::string toJson() const;
    /// Names of the actions a binding triggers, sorted.
    [[nodiscard]] std::vector<std::string> usedBy(const InputBinding& binding) const;
};

/// Devices Input::beginCapture listens to.
struct CaptureDevices {
    bool keyboard = true;
    bool mouse = true; ///< Buttons and wheel, not motion.
    bool gamepad = true;
};

/// The kinds of devices a player can hold.
enum class InputDevice : std::uint8_t { Keyboard, Gamepad, Touch };
/// "keyboard" (and mouse), "gamepad", or "touch".
std::string_view inputDeviceName(InputDevice device);

/// Current input state. The platform layer (or a test) feeds it raw device
/// state; games read it through named actions.
///
/// "Pressed" and "released" edges stay set until endStep() is called, which
/// the runtime does after each fixed simulation step. That way a tap that
/// lands in a frame with no simulation step is not lost, and one that lands in
/// a frame with two steps is seen exactly once.
class Input {
public:
    // --- Feeding state (platform layer, tests, replays) ---------------------
    void setKey(Key key, bool down);
    void setButton(GamepadButton button, bool down);
    /// Axis value in [-1, 1] (triggers use [0, 1]).
    void setAxis(GamepadAxis axis, float value);
    void setMouseButton(MouseButton button, bool down);
    /// Cursor position in window pixels (origin top-left, +Y down).
    void setMousePosition(Vec2 pixels);
    /// Whether the cursor is over the game's view. Mouse motion sets it (not the
    /// window's mouse-enter event, which can arrive before the position is
    /// known), mouse-leave clears it; tools that show the
    /// game in part of a window (the editor) set it themselves.
    void setPointerInside(bool inside) { m_pointerInside = inside; }
    /// Adds relative mouse motion in pixels (works while the cursor is captured).
    void addMouseMotion(Vec2 pixels);
    /// Adds wheel movement (+Y is away from the user).
    void addWheel(float amount);
    /// Presses a named action by how far it is pushed, 0 to 1, whatever its bindings are: for
    /// on-screen controls. It stays until set again; 0 lets go.
    void setAction(std::string_view action, float strength);
    /// Two fingers moving apart (above 0) or together, in wheel notches. It moves the wheel, and
    /// presses what is bound to it once for each whole notch.
    void addPinch(float notches);
    /// Two fingers dragging, in pixels, and turning, in radians (counter-clockwise).
    void addPan(Vec2 pixels) { m_pan += pixels; }
    void addTwist(float radians) { m_twist += radians; }
    /// What the player uses, where the first event has yet to tell (phones start with touch).
    void setDevice(InputDevice device) { m_device = device; }
    /// Clears transient edges, mouse motion, and wheel. Call once after each simulation step.
    void endStep();
    /// Releases everything, e.g. when the window loses focus.
    void releaseAll();

    /// Applies one SDL event (keyboard, mouse, gamepad). Returns true if it was input.
    bool handleEvent(const SDL_Event& event);

    // --- Raw queries ---------------------------------------------------------
    [[nodiscard]] bool keyDown(Key key) const;
    [[nodiscard]] bool keyPressed(Key key) const;
    [[nodiscard]] bool buttonDown(GamepadButton button) const;
    [[nodiscard]] float axis(GamepadAxis axis) const;
    [[nodiscard]] bool mouseDown(MouseButton button) const;
    [[nodiscard]] bool mousePressed(MouseButton button) const;
    [[nodiscard]] bool mouseReleased(MouseButton button) const;
    [[nodiscard]] Vec2 mousePosition() const { return m_mousePosition; }
    /// See setPointerInside. False until the mouse first moves over the window.
    [[nodiscard]] bool pointerInside() const { return m_pointerInside; }
    /// Mouse motion in pixels since the last endStep().
    [[nodiscard]] Vec2 mouseDelta() const { return m_mouseDelta; }
    /// Wheel movement since the last endStep().
    [[nodiscard]] float wheel() const { return m_wheel; }

    /// How far two fingers dragged and turned since the last endStep(), as fed to addPan() and
    /// addTwist(). Pinching is wheel().
    [[nodiscard]] Vec2 pan() const { return m_pan; }
    [[nodiscard]] float twist() const { return m_twist; }
    /// The device the player used last, for button hints and on-screen controls.
    [[nodiscard]] InputDevice device() const { return m_device; }

    // --- Actions -------------------------------------------------------------
    /// Sets the game's default bindings, dropping any changes made to them.
    void setActionMap(ActionMap map);
    [[nodiscard]] const ActionMap& actionMap() const { return m_map; }

    /// True while any binding of the action is held. Unknown actions are false.
    [[nodiscard]] bool actionDown(std::string_view action) const;
    /// True if the action went from up to down since the last endStep().
    /// Sticks and triggers count as pressed once pushed about half way.
    [[nodiscard]] bool actionPressed(std::string_view action) const;
    /// True if the action went from down to up since the last endStep().
    [[nodiscard]] bool actionReleased(std::string_view action) const;
    /// -1 when only `negative` is down, +1 for only `positive`, 0 for both or
    /// neither. Analog axis bindings give values in between.
    [[nodiscard]] float actionAxis(std::string_view negative, std::string_view positive) const;

    // --- Rebinding -----------------------------------------------------------
    /// Waits for the next key, button, wheel notch, or stick push on these
    /// devices and keeps it for takeCaptured(). That input is hidden from
    /// actions until it is released, so binding a key does not also trigger it.
    void beginCapture(CaptureDevices devices = {});
    void cancelCapture();
    /// True from beginCapture until something is captured or it is cancelled.
    [[nodiscard]] bool capturing() const { return m_capture.has_value(); }
    /// What was captured, once; nullopt while waiting.
    std::optional<InputBinding> takeCaptured();
    /// True if this event could end the current capture. The runtime uses it
    /// to hand such events to the input before the UI can use them.
    [[nodiscard]] bool wantsForCapture(const SDL_Event& event) const;

    /// Replaces an action's bindings (empty unbinds it). False if the game has no such action.
    bool setBindings(std::string_view action, std::vector<InputBinding> bindings);
    /// Returns every action, or one, to the game's defaults.
    void resetBindings();
    bool resetBindings(std::string_view action);
    /// Only the actions whose bindings differ from the defaults, for saving.
    [[nodiscard]] ActionMap changedBindings() const;
    /// Applies saved changes on top of the current bindings.
    void applyBindings(const ActionMap& changes);

    /// Deflection below this is ignored on analog sticks.
    float deadZone = 0.25f;

private:
    struct ButtonState {
        bool down = false;
        bool pressed = false;
        bool released = false;
    };
    static void apply(ButtonState& state, bool down);
    struct AxisState {
        float value = 0.0f;
        ButtonState positive;
        ButtonState negative;
        bool swallowed = false; ///< Captured, and not yet back at rest.
    };
    [[nodiscard]] float axisStrength(float value) const;
    [[nodiscard]] const ButtonState& axisSide(const InputBinding& binding) const;
    [[nodiscard]] bool accepts(InputBinding::Kind kind) const;
    /// Ends a waiting capture with this binding. False if none wants it.
    bool capture(const InputBinding& binding);
    [[nodiscard]] float bindingValue(const InputBinding& binding) const;
    [[nodiscard]] const std::vector<InputBinding>* bindings(std::string_view action) const;

    struct SetAction {
        float strength = 0.0f;
        ButtonState state;
    };
    [[nodiscard]] const SetAction* setActionState(std::string_view action) const;
    void noteDevice(const SDL_Event& event);

    std::array<ButtonState, static_cast<std::size_t>(Key::Count)> m_keys{};
    std::array<ButtonState, static_cast<std::size_t>(GamepadButton::Count)> m_buttons{};
    std::array<AxisState, static_cast<std::size_t>(GamepadAxis::Count)> m_axes{};
    std::array<ButtonState, static_cast<std::size_t>(MouseButton::Count)> m_mouse{};
    Vec2 m_mousePosition;
    bool m_pointerInside = false;
    Vec2 m_mouseDelta;
    float m_wheel = 0.0f;
    float m_pinched = 0.0f; ///< the part of a notch that pinching has yet to complete
    Vec2 m_pan;
    float m_twist = 0.0f;
    InputDevice m_device = InputDevice::Keyboard;
    std::map<std::string, SetAction, std::less<>> m_setActions;
    ActionMap m_defaults;
    ActionMap m_map;
    std::optional<CaptureDevices> m_capture;
    std::optional<InputBinding> m_captured;
};

} // namespace splitter
