#pragma once

#include "splitter/core/Math.hpp"
#include "splitter/ecs/Entity.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace splitter {

class ComponentRegistry;
class Input;
class Localization;
class Renderer2D;
class TextRenderer;
class Texture;
class World;

// On-screen controls for touch screens. They press the same named actions as keys and gamepad
// buttons do, so nothing else in a game changes. They show while the player is touching the
// screen, and hide once a keyboard, mouse, or gamepad is used (see Input::device).
//
// Sizes and offsets are in interface pixels (see Game::uiScale), measured from `anchor`, a point
// of the screen without its notches and rounded corners: {0,0} = top-left, {1,1} = bottom-right.

/// A round button that holds an action down.
struct TouchButton {
    std::string action;
    /// What it says: a letter, a word, or a symbol such as "↑" or "II".
    std::string text;
    /// Shows the translation with this key, if there is one, instead of `text`.
    std::string key;
    /// Asset path of an image to show instead of text.
    std::string icon;
    Vec2 anchor{1.0f, 1.0f};
    Vec2 offset{-90.0f, -90.0f};
    float radius = 48.0f;
    Color color{1.0f, 1.0f, 1.0f, 0.35f};
    bool visible = true;
};

/// A thumb stick. It presses up to four actions, by how far it is pushed, like a gamepad's.
/// Leave out the ones it should not have: a stick with only `left` and `right` moves sideways.
struct TouchStick {
    std::string left;
    std::string right;
    std::string up;
    std::string down;
    /// Held while the thumb is well past the rim, such as "sprint".
    std::string pushed;
    Vec2 anchor{0.0f, 1.0f};
    Vec2 offset{150.0f, -150.0f};
    float radius = 80.0f;
    /// How far from its place a touch still takes hold of it, in radii. It moves to the thumb.
    float reach = 2.0f;
    Color color{1.0f, 1.0f, 1.0f, 0.35f};
    bool visible = true;
};

/// A part of the screen where dragging looks around: it moves the mouse (Input::mouseDelta), as
/// FirstPersonCamera expects. Buttons and sticks on top of it come first. It draws nothing.
struct TouchLook {
    /// Fractions of the screen.
    Rect area{0.4f, 0.0f, 0.6f, 1.0f};
    /// Mouse pixels per interface pixel dragged.
    float sensitivity = 1.5f;
    /// Pressed for a moment by a quick tap that does not drag. Empty for nothing.
    std::string tap;
    bool visible = true;
};

void registerTouchComponents(ComponentRegistry& registry);

/// Follows fingers: gives them to the controls above, or to the UI, or else turns them into what
/// a mouse would do, so that games made for a mouse work:
///   - one finger is the left button (a touch waits a tenth of a second for a second finger);
///   - two fingers pinch (Input::wheel), drag (Input::pan), and turn (Input::twist);
///   - a tap with two fingers is the right button.
/// Positions are in interface pixels.
class TouchControls {
public:
    /// What the UI is told about a finger that came down on a document.
    enum class Phase : std::uint8_t { Down, Move, Up, Cancel };
    struct UiHooks {
        /// Whether a document is under this point.
        std::function<bool(Vec2)> covers;
        std::function<void(Phase, std::uint64_t finger, Vec2)> touch;
    };

    explicit TouchControls(Input& input) : m_input(input) {}

    void setUi(UiHooks hooks) { m_ui = std::move(hooks); }
    /// The part of the screen that controls are placed in, and the whole of it.
    void setScreen(Rect safeArea, Vec2 size);
    [[nodiscard]] Rect safeArea() const { return m_safe; }

    /// `time` is in seconds and only ever grows.
    void fingerDown(World& world, std::uint64_t id, Vec2 position, double time);
    void fingerMove(World& world, std::uint64_t id, Vec2 position, double time);
    void fingerUp(World& world, std::uint64_t id, Vec2 position, double time);
    /// Lets go of everything without a tap, for example when the game goes to the background.
    void cancel();
    /// Once per frame, after the simulation: presses that were waiting for a second finger, what
    /// two fingers did (each sends its own events, so that only now both have moved), and controls
    /// that went.
    void update(World& world, double time);

    [[nodiscard]] std::size_t fingerCount() const { return m_fingers.size(); }

    /// Draws the controls. `scale` is pixels per interface pixel; `image` finds an icon.
    void draw(World& world, Renderer2D& renderer, TextRenderer* text,
              const Localization* localization,
              const std::function<const Texture*(const std::string&)>& image, float scale,
              int layer = 1500) const;

private:
    enum class Role : std::uint8_t {
        Ignored, ///< until it is lifted
        Ui,
        Button,
        Stick,
        Look,
        Waiting, ///< will press the left button, unless a second finger comes
        Pointer, ///< holds the left button
        Gesture
    };
    struct Finger {
        Role role = Role::Ignored;
        Entity control;
        Vec2 start;
        Vec2 position;
        double time = 0.0; ///< when it came down
        bool moved = false;
        bool fresh = false; ///< pressed the button since the last update()
    };
    struct Pair {
        Vec2 center;
        float distance = 0.0f;
        float angle = 0.0f;
    };

    [[nodiscard]] Vec2 place(Vec2 anchor, Vec2 offset) const;
    [[nodiscard]] Entity buttonAt(World& world, Vec2 position, Entity holding) const;
    [[nodiscard]] Entity stickAt(World& world, Vec2 position) const;
    [[nodiscard]] Entity lookAt(World& world, Vec2 position) const;
    [[nodiscard]] bool usable(World& world, const Finger& finger) const;
    [[nodiscard]] const Finger* holding(Entity control) const;
    /// Presses the actions that the fingers on controls add up to, and releases the others.
    void applyActions(World& world);
    void press(Finger& finger);
    void beginGesture(double time);
    void updateGesture();
    [[nodiscard]] std::vector<const Finger*> gestureFingers() const;
    [[nodiscard]] static Pair pairOf(const Finger& a, const Finger& b);
    void moveMouse(Vec2 position, bool drag);

    Input& m_input;
    UiHooks m_ui;
    Rect m_safe{0.0f, 0.0f, 1280.0f, 720.0f};
    Vec2 m_size{1280.0f, 720.0f};
    std::map<std::uint64_t, Finger> m_fingers;
    std::map<std::string, float, std::less<>> m_actions; ///< what applyActions pressed
    Pair m_pair;
    double m_gestureTime = 0.0;
    float m_turned = 0.0f; ///< since the gesture began
    bool m_turning = false;
};

} // namespace splitter
