#include "splitter/ui/TouchControls.hpp"

#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/loc/Localization.hpp"
#include "splitter/platform/Input.hpp"
#include "splitter/render/Renderer2D.hpp"
#include "splitter/render/Text.hpp"
#include "splitter/render/Texture.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace splitter {

namespace {

/// Interface pixels a finger may shake and still count as tapping.
constexpr float kSlop = 10.0f;
/// Seconds a touch waits for a second finger before it presses the left button.
constexpr double kPairDelay = 0.1;
/// Seconds within which a finger that goes down and up has tapped.
constexpr double kTapTime = 0.3;
/// How far two fingers turn before it counts as turning, in radians (about 10 degrees).
constexpr float kTurnSlop = 0.17f;
/// A button is a little larger for a finger than it looks.
constexpr float kButtonSlack = 1.25f;
/// A finger on a button may wander this far before it lets go, in radii.
constexpr float kButtonHold = 1.7f;
/// Part of a stick's way that does nothing.
constexpr float kStickRest = 0.12f;
/// How far from the center counts as past the rim, in radii.
constexpr float kPushed = 1.35f;

float distanceBetween(Vec2 a, Vec2 b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}

bool inside(const Rect& r, Vec2 p) {
    return p.x >= r.x && p.y >= r.y && p.x < r.x + r.w && p.y < r.y + r.h;
}

/// How far a stick is pushed, each way in [-1, 1].
Vec2 stickValue(Vec2 from, Vec2 to, float radius) {
    const Vec2 d = to - from;
    const float reach = std::hypot(d.x, d.y) / std::max(radius, 1.0f);
    if (reach <= kStickRest) {
        return {};
    }
    const float strength = std::min((reach - kStickRest) / (1.0f - kStickRest), 1.0f);
    return d * (strength / std::hypot(d.x, d.y));
}

/// A filled circle, or a ring if `inner` is above zero, with a soft edge one pixel wide.
void drawRing(Renderer2D& renderer, Vec2 center, float inner, float outer, Color color, int layer) {
    constexpr int kSides = 48;
    constexpr int kLoops = 4;
    const std::array<float, kLoops> radii{std::max(inner - 0.5f, 0.0f),
                                          std::max(inner, 0.0f) + 0.5f, outer - 0.5f, outer + 0.5f};
    Color clear = color;
    clear.a = 0.0f;
    const std::array<Color, kLoops> colors{inner > 0.0f ? clear : color, color, color, clear};
    std::vector<Vertex2D> vertices;
    std::vector<int> indices;
    vertices.reserve(kLoops * kSides);
    indices.reserve((kLoops - 1) * kSides * 6);
    for (std::size_t loop = 0; loop < kLoops; ++loop) {
        for (int i = 0; i < kSides; ++i) {
            const float angle = 2.0f * kPi * static_cast<float>(i) / static_cast<float>(kSides);
            vertices.push_back(
                {{std::cos(angle) * radii[loop], std::sin(angle) * radii[loop]}, colors[loop], {}});
        }
    }
    for (int loop = 0; loop + 1 < kLoops; ++loop) {
        for (int i = 0; i < kSides; ++i) {
            const int a = loop * kSides + i;
            const int b = loop * kSides + (i + 1) % kSides;
            for (const int index : {a, b, a + kSides, b, b + kSides, a + kSides}) {
                indices.push_back(index);
            }
        }
    }
    renderer.drawScreenGeometry(nullptr, vertices, indices, center, std::nullopt, layer);
}

Color faded(Color color, float alpha) {
    color.a = std::min(color.a * alpha, 1.0f);
    return color;
}

} // namespace

void registerTouchComponents(ComponentRegistry& registry) {
    registry.add<TouchButton>("TouchButton")
        .field("action", &TouchButton::action)
        .field("text", &TouchButton::text)
        .field("key", &TouchButton::key)
        .field("icon", &TouchButton::icon)
        .field("anchor", &TouchButton::anchor)
        .field("offset", &TouchButton::offset)
        .field("radius", &TouchButton::radius)
        .field("color", &TouchButton::color)
        .field("visible", &TouchButton::visible);
    registry.add<TouchStick>("TouchStick")
        .field("left", &TouchStick::left)
        .field("right", &TouchStick::right)
        .field("up", &TouchStick::up)
        .field("down", &TouchStick::down)
        .field("pushed", &TouchStick::pushed)
        .field("anchor", &TouchStick::anchor)
        .field("offset", &TouchStick::offset)
        .field("radius", &TouchStick::radius)
        .field("reach", &TouchStick::reach)
        .field("color", &TouchStick::color)
        .field("visible", &TouchStick::visible);
    registry.add<TouchLook>("TouchLook")
        .field("area", &TouchLook::area)
        .field("sensitivity", &TouchLook::sensitivity)
        .field("tap", &TouchLook::tap)
        .field("visible", &TouchLook::visible);
}

void TouchControls::setScreen(Rect safeArea, Vec2 size) {
    m_safe = safeArea;
    m_size = size;
}

Vec2 TouchControls::place(Vec2 anchor, Vec2 offset) const {
    return {m_safe.x + anchor.x * m_safe.w + offset.x, m_safe.y + anchor.y * m_safe.h + offset.y};
}

// --- Finding controls ------------------------------------------------------------------

Entity TouchControls::buttonAt(World& world, Vec2 position, Entity held) const {
    Entity best = kNullEntity;
    float nearest = 0.0f;
    world.each<TouchButton>([&](Entity e, TouchButton& b) {
        // In radii, so that of two buttons the one the finger is deeper in wins.
        const float away =
            distanceBetween(position, place(b.anchor, b.offset)) / std::max(b.radius, 1.0f);
        const float reach = e == held ? kButtonHold : kButtonSlack;
        if (b.visible && away <= reach && (!best.valid() || away < nearest)) {
            best = e;
            nearest = away;
        }
    });
    return best;
}

Entity TouchControls::stickAt(World& world, Vec2 position) const {
    Entity best = kNullEntity;
    float nearest = 0.0f;
    world.each<TouchStick>([&](Entity e, TouchStick& s) {
        const float away =
            distanceBetween(position, place(s.anchor, s.offset)) / std::max(s.radius, 1.0f);
        if (s.visible && away <= std::max(s.reach, 1.0f) && holding(e) == nullptr &&
            (!best.valid() || away < nearest)) {
            best = e;
            nearest = away;
        }
    });
    return best;
}

Entity TouchControls::lookAt(World& world, Vec2 position) const {
    Entity found = kNullEntity;
    world.each<TouchLook>([&](Entity e, TouchLook& look) {
        const Rect area{look.area.x * m_size.x, look.area.y * m_size.y, look.area.w * m_size.x,
                        look.area.h * m_size.y};
        if (!found.valid() && look.visible && inside(area, position)) {
            found = e;
        }
    });
    return found;
}

const TouchControls::Finger* TouchControls::holding(Entity control) const {
    for (const auto& [id, finger] : m_fingers) {
        if (finger.control == control &&
            (finger.role == Role::Button || finger.role == Role::Stick)) {
            return &finger;
        }
    }
    return nullptr;
}

bool TouchControls::usable(World& world, const Finger& finger) const {
    if (!world.alive(finger.control)) {
        return false;
    }
    if (finger.role == Role::Stick) {
        const auto* stick = world.get<TouchStick>(finger.control);
        return stick != nullptr && stick->visible;
    }
    if (finger.role == Role::Look) {
        const auto* look = world.get<TouchLook>(finger.control);
        return look != nullptr && look->visible;
    }
    const auto* button = world.get<TouchButton>(finger.control);
    return button != nullptr && button->visible;
}

// --- What fingers do ---------------------------------------------------------------------

void TouchControls::applyActions(World& world) {
    std::map<std::string, float, std::less<>> now;
    const auto hold = [&now](const std::string& action, float strength) {
        if (!action.empty()) {
            float& value = now[action];
            value = std::max(value, strength);
        }
    };
    for (const auto& [id, finger] : m_fingers) {
        if ((finger.role != Role::Button && finger.role != Role::Stick) || !usable(world, finger)) {
            continue;
        }
        if (finger.role == Role::Button) {
            hold(world.get<TouchButton>(finger.control)->action, 1.0f);
            continue;
        }
        const TouchStick& stick = *world.get<TouchStick>(finger.control);
        const Vec2 value = stickValue(finger.start, finger.position, stick.radius);
        hold(stick.left, std::max(-value.x, 0.0f));
        hold(stick.right, std::max(value.x, 0.0f));
        hold(stick.up, std::max(-value.y, 0.0f));
        hold(stick.down, std::max(value.y, 0.0f));
        const float away = distanceBetween(finger.start, finger.position);
        hold(stick.pushed, away > stick.radius * kPushed ? 1.0f : 0.0f);
    }
    for (const auto& [action, strength] : m_actions) {
        if (!now.contains(action)) {
            m_input.setAction(action, 0.0f);
        }
    }
    for (const auto& [action, strength] : now) {
        m_input.setAction(action, strength);
    }
    m_actions = std::move(now);
}

void TouchControls::moveMouse(Vec2 position, bool drag) {
    if (drag) {
        m_input.addMouseMotion(position - m_input.mousePosition());
    }
    m_input.setMousePosition(position);
    m_input.setPointerInside(true);
}

void TouchControls::press(Finger& finger) {
    // The game sees the button go down where the finger did, and only then the way it has gone.
    finger.role = Role::Pointer;
    finger.fresh = true;
    moveMouse(finger.start, false);
    m_input.setMouseButton(MouseButton::Left, true);
}

void TouchControls::fingerDown(World& world, std::uint64_t id, Vec2 position, double time) {
    if (m_fingers.contains(id)) {
        fingerUp(world, id, position, time);
    }
    Finger finger;
    finger.start = finger.position = position;
    finger.time = time;
    if (m_ui.covers && m_ui.covers(position)) {
        // Documents follow one finger at a time, as they do one mouse.
        const bool busy = std::any_of(m_fingers.begin(), m_fingers.end(),
                                      [](const auto& f) { return f.second.role == Role::Ui; });
        finger.role = busy ? Role::Ignored : Role::Ui;
    } else if (finger.control = buttonAt(world, position, kNullEntity); finger.control.valid()) {
        finger.role = Role::Button;
    } else if (finger.control = stickAt(world, position); finger.control.valid()) {
        finger.role = Role::Stick;
        // The stick moves to the thumb: finger.start is its center until the thumb lifts.
    } else if (finger.control = lookAt(world, position); finger.control.valid()) {
        finger.role = Role::Look;
    } else {
        bool pointing = false;
        Finger* waiting = nullptr;
        for (auto& [other, f] : m_fingers) {
            pointing = pointing || f.role == Role::Pointer || f.role == Role::Gesture;
            waiting = f.role == Role::Waiting ? &f : waiting;
        }
        if (waiting != nullptr) {
            waiting->role = Role::Gesture;
            finger.role = Role::Gesture;
        } else {
            finger.role = pointing ? Role::Ignored : Role::Waiting;
        }
    }
    const Role role = finger.role;
    m_fingers.emplace(id, finger);
    if (role == Role::Gesture) {
        beginGesture(time);
    } else if (role == Role::Ui && m_ui.touch) {
        m_ui.touch(Phase::Down, id, position);
    }
    applyActions(world);
}

void TouchControls::fingerMove(World& world, std::uint64_t id, Vec2 position, double /*time*/) {
    const auto it = m_fingers.find(id);
    if (it == m_fingers.end()) {
        return;
    }
    Finger& finger = it->second;
    const Vec2 delta = position - finger.position;
    finger.position = position;
    finger.moved = finger.moved || distanceBetween(position, finger.start) > kSlop;
    switch (finger.role) {
    case Role::Ui:
        if (m_ui.touch) {
            m_ui.touch(Phase::Move, id, position);
        }
        break;
    case Role::Button:
        // Sliding from one button to the next presses that one.
        finger.control = buttonAt(world, position, finger.control);
        break;
    case Role::Look:
        if (usable(world, finger)) {
            m_input.addMouseMotion(delta * world.get<TouchLook>(finger.control)->sensitivity);
        }
        break;
    case Role::Waiting:
        if (finger.moved) {
            press(finger);
        }
        break;
    case Role::Pointer:
        // A finger that shakes still clicks in one place.
        if (finger.moved && !finger.fresh) {
            moveMouse(position, true);
        }
        break;
    case Role::Gesture: // see update()
    case Role::Stick:
    case Role::Ignored:
        break;
    }
    applyActions(world);
}

void TouchControls::fingerUp(World& world, std::uint64_t id, Vec2 position, double time) {
    fingerMove(world, id, position, time);
    const auto it = m_fingers.find(id);
    if (it == m_fingers.end()) {
        return;
    }
    Finger finger = it->second;
    const bool tapped = !finger.moved && time - finger.time < kTapTime;
    if (finger.role == Role::Gesture) {
        updateGesture();
        // The other finger does nothing more on its own. If neither moved, that was a tap.
        bool still = tapped && !m_turning;
        for (auto& [other, f] : m_fingers) {
            if (other != id && f.role == Role::Gesture) {
                still = still && !f.moved && time - m_gestureTime < kTapTime;
                f.role = Role::Ignored;
            }
        }
        if (still) {
            moveMouse(m_pair.center, false);
            m_input.setMouseButton(MouseButton::Right, true);
            m_input.setMouseButton(MouseButton::Right, false);
        }
        m_input.setPointerInside(false);
    }
    m_fingers.erase(it);
    switch (finger.role) {
    case Role::Ui:
        if (m_ui.touch) {
            m_ui.touch(Phase::Up, id, position);
        }
        break;
    case Role::Waiting:
        press(finger);
        [[fallthrough]];
    case Role::Pointer:
        if (finger.moved) {
            moveMouse(position, true);
        }
        m_input.setMouseButton(MouseButton::Left, false);
        m_input.setPointerInside(false); // nothing hovers once the finger is gone
        break;
    case Role::Look:
        if (tapped && usable(world, finger)) {
            if (const std::string& action = world.get<TouchLook>(finger.control)->tap;
                !action.empty() && !m_actions.contains(action)) {
                m_input.setAction(action, 1.0f);
                m_input.setAction(action, 0.0f);
            }
        }
        break;
    default:
        break;
    }
    applyActions(world);
}

void TouchControls::cancel() {
    for (const auto& [id, finger] : m_fingers) {
        if (finger.role == Role::Ui && m_ui.touch) {
            m_ui.touch(Phase::Cancel, id, finger.position);
        } else if (finger.role == Role::Pointer) {
            m_input.setMouseButton(MouseButton::Left, false);
            m_input.setPointerInside(false);
        }
    }
    m_fingers.clear();
    for (const auto& [action, strength] : m_actions) {
        m_input.setAction(action, 0.0f);
    }
    m_actions.clear();
}

void TouchControls::update(World& world, double time) {
    updateGesture();
    for (auto& [id, finger] : m_fingers) {
        if (finger.role == Role::Pointer && finger.fresh) {
            finger.fresh = false;
            if (finger.moved) {
                moveMouse(finger.position, true);
            }
        }
        if (finger.role == Role::Waiting && time - finger.time >= kPairDelay) {
            press(finger);
        }
    }
    if (!m_fingers.empty() || !m_actions.empty()) {
        applyActions(world); // a control may have been hidden or destroyed under the finger
    }
}

// --- Two fingers ---------------------------------------------------------------------------

std::vector<const TouchControls::Finger*> TouchControls::gestureFingers() const {
    std::vector<const Finger*> pair;
    for (const auto& [id, finger] : m_fingers) {
        if (finger.role == Role::Gesture) {
            pair.push_back(&finger);
        }
    }
    return pair;
}

TouchControls::Pair TouchControls::pairOf(const Finger& a, const Finger& b) {
    const Vec2 d = b.position - a.position;
    return {(a.position + b.position) * 0.5f, std::max(std::hypot(d.x, d.y), 1.0f),
            std::atan2(d.y, d.x)};
}

void TouchControls::beginGesture(double time) {
    const auto pair = gestureFingers();
    if (pair.size() == 2) {
        m_pair = pairOf(*pair[0], *pair[1]);
        m_gestureTime = time;
        m_turned = 0.0f;
        m_turning = false;
    }
}

void TouchControls::updateGesture() {
    const auto pair = gestureFingers();
    if (pair.size() != 2) {
        return;
    }
    const Pair now = pairOf(*pair[0], *pair[1]);
    if (!pair[0]->moved && !pair[1]->moved) {
        return; // it may still be a tap
    }
    m_input.addPan(now.center - m_pair.center);
    // One wheel notch for each tenth the fingers move apart.
    m_input.addPinch(std::log(now.distance / m_pair.distance) / std::log(1.1f));
    // The screen's Y points down, so its angles grow clockwise.
    const float turn = -std::remainder(now.angle - m_pair.angle, 2.0f * kPi);
    m_turned += turn;
    if (m_turning) {
        m_input.addTwist(turn);
    } else if (std::abs(m_turned) > kTurnSlop) {
        m_turning = true; // from here on: pinching should not also turn a little
    }
    m_pair = now;
}

// --- Drawing ---------------------------------------------------------------------------------

void TouchControls::draw(World& world, Renderer2D& renderer, TextRenderer* text,
                         const Localization* localization,
                         const std::function<const Texture*(const std::string&)>& image,
                         float scale, int layer) const {
    world.each<TouchStick>([&](Entity e, TouchStick& s) {
        if (!s.visible) {
            return;
        }
        const Finger* finger = holding(e);
        const Vec2 center = finger != nullptr ? finger->start : place(s.anchor, s.offset);
        Vec2 knob = center;
        if (finger != nullptr) {
            const Vec2 d = finger->position - center;
            const float away = std::hypot(d.x, d.y);
            knob = center + d * (away > s.radius ? s.radius / away : 1.0f);
            // One that only goes sideways shows it.
            knob.x = s.left.empty() && s.right.empty() ? center.x : knob.x;
            knob.y = s.up.empty() && s.down.empty() ? center.y : knob.y;
        }
        const float line = std::max(s.radius * 0.035f, 1.5f) * scale;
        const float r = s.radius * scale;
        drawRing(renderer, center * scale, 0.0f, r, faded(s.color, 0.3f), layer);
        drawRing(renderer, center * scale, r - line, r, s.color, layer);
        drawRing(renderer, knob * scale, 0.0f, r * 0.42f,
                 faded(s.color, finger != nullptr ? 1.8f : 1.2f), layer);
    });
    world.each<TouchButton>([&](Entity e, TouchButton& b) {
        if (!b.visible) {
            return;
        }
        const bool held = holding(e) != nullptr;
        const Vec2 center = place(b.anchor, b.offset) * scale;
        const float r = b.radius * scale;
        const float line = std::max(b.radius * 0.05f, 1.5f) * scale;
        drawRing(renderer, center, 0.0f, r, faded(b.color, held ? 1.6f : 0.5f), layer);
        drawRing(renderer, center, r - line, r, faded(b.color, 1.4f), layer);
        const Color ink = faded(b.color, 2.6f);
        if (!b.icon.empty()) {
            if (const Texture* icon = image(b.icon)) {
                const float half = r * 0.6f;
                const Rect whole{0.0f, 0.0f, static_cast<float>(icon->width()),
                                 static_cast<float>(icon->height())};
                renderer.drawScreenImage(icon, whole,
                                         {center.x - half, center.y - half, 2 * half, 2 * half},
                                         ink, layer);
            }
            return;
        }
        std::string words = b.text;
        if (!b.key.empty() && localization != nullptr) {
            words = localization->find(b.key).value_or(words);
        }
        if (text == nullptr || words.empty()) {
            return;
        }
        // As large as fits, down to a size that long words still fit in at.
        TextStyle style;
        style.color = ink;
        style.align = TextAlign::Center;
        style.size = std::round(r * 0.65f);
        const Vec2 size = text->measure(words, style);
        if (const float most = r * 1.6f; size.x > most) {
            style.size = std::max(std::round(style.size * most / size.x), 1.0f);
        }
        text->drawScreen(words, center, {0.5f, 0.5f}, style, layer);
    });
}

} // namespace splitter
