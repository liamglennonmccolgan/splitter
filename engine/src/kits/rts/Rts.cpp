#include "splitter/kits/rts/Rts.hpp"

#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/nav/Navigation.hpp"
#include "splitter/script/ScriptEngine.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace splitter::rts {

void registerComponents(ComponentRegistry& registry) {
    registry.add<Selectable>("Selectable")
        .field("team", &Selectable::team)
        .field("radius", &Selectable::radius)
        .field("height", &Selectable::height)
        .field("selected", &Selectable::selected);
}

namespace {

/// Boxes smaller than this many pixels across are clicks.
constexpr float kClickSize = 4.0f;
/// Extra pixels around a unit that still count as clicking it.
constexpr float kClickSlack = 4.0f;

Vec3 centerOf(const Transform3D& t, const Selectable& s) {
    return t.position + Vec3{0.0f, s.height, 0.0f};
}

} // namespace

Entity pickAt(World& world, const ScreenView& view, Vec2 pixel, const std::string& team) {
    Entity best = kNullEntity;
    float bestScore = std::numeric_limits<float>::max();
    world.each<Selectable, Transform3D>([&](Entity e, Selectable& s, Transform3D& t) {
        if (s.team != team) {
            return;
        }
        const Vec3 c = centerOf(t, s);
        const auto center = worldToScreen(view.viewProjection, c, view.viewport);
        if (!center) {
            return;
        }
        // The unit's size on screen: project its radius sideways both ways.
        float pixels = 0.0f;
        for (const Vec3 side : {Vec3{s.radius, 0.0f, 0.0f}, Vec3{0.0f, 0.0f, s.radius}}) {
            if (const auto p = worldToScreen(view.viewProjection, c + side, view.viewport)) {
                pixels = std::max(pixels, std::hypot(p->x - center->x, p->y - center->y));
            }
        }
        const float d = std::hypot(pixel.x - center->x, pixel.y - center->y);
        if (d > pixels + kClickSlack) {
            return;
        }
        const float score = d / std::max(pixels, 1.0f);
        if (score < bestScore) {
            bestScore = score;
            best = e;
        }
    });
    return best;
}

int selectInBox(World& world, const ScreenView& view, Rect box, const std::string& team,
                bool additive) {
    const float x0 = std::min(box.x, box.x + box.w);
    const float x1 = std::max(box.x, box.x + box.w);
    const float y0 = std::min(box.y, box.y + box.h);
    const float y1 = std::max(box.y, box.y + box.h);
    const bool click = x1 - x0 < kClickSize && y1 - y0 < kClickSize;
    const Entity clicked =
        click ? pickAt(world, view, {(x0 + x1) * 0.5f, (y0 + y1) * 0.5f}, team) : kNullEntity;
    int count = 0;
    world.each<Selectable, Transform3D>([&](Entity e, Selectable& s, Transform3D& t) {
        if (s.team != team) {
            return;
        }
        bool inside = false;
        if (click) {
            inside = e == clicked;
        } else if (const auto p =
                       worldToScreen(view.viewProjection, centerOf(t, s), view.viewport)) {
            inside = p->x >= x0 && p->x <= x1 && p->y >= y0 && p->y <= y1;
        }
        s.selected = inside || (additive && s.selected);
        count += s.selected ? 1 : 0;
    });
    return count;
}

std::vector<Entity> selected(World& world, const std::string& team) {
    std::vector<Entity> result;
    world.each<Selectable>([&](Entity e, Selectable& s) {
        if (s.selected && s.team == team) {
            result.push_back(e);
        }
    });
    std::sort(result.begin(), result.end(), [](Entity a, Entity b) { return a.index < b.index; });
    return result;
}

std::vector<Vec3> formationSlots(Vec3 center, Vec3 facing, int count, float spacing) {
    std::vector<Vec3> slots;
    if (count <= 0) {
        return slots;
    }
    Vec3 forward{facing.x, 0.0f, facing.z};
    forward = lengthSquared(forward) > 1e-8f ? normalize(forward) : kForward;
    const Vec3 right{-forward.z, 0.0f, forward.x};
    // Wider than deep, as armies march: about two columns for every row.
    const int columns = std::clamp(
        static_cast<int>(std::ceil(std::sqrt(static_cast<float>(count) * 2.0f))), 1, count);
    const int rows = (count + columns - 1) / columns;
    slots.reserve(static_cast<std::size_t>(count));
    for (int row = 0; row < rows; ++row) {
        const int inRow = std::min(columns, count - row * columns);
        const float ahead =
            (static_cast<float>(rows - 1) * 0.5f - static_cast<float>(row)) * spacing;
        for (int c = 0; c < inRow; ++c) {
            const float across =
                (static_cast<float>(c) - static_cast<float>(inRow - 1) * 0.5f) * spacing;
            slots.push_back(center + forward * ahead + right * across);
        }
    }
    return slots;
}

int moveInFormation(World& world, NavWorld& nav, const std::vector<Entity>& units, Vec3 point,
                    float spacing) {
    struct Unit {
        Entity entity;
        Vec3 position;
    };
    std::vector<Unit> group;
    Vec3 centroid;
    for (const Entity e : units) {
        const auto* t = world.get<Transform3D>(e);
        if (t != nullptr && world.has<NavAgent>(e)) {
            group.push_back({e, t->position});
            centroid += t->position;
        }
    }
    if (group.empty()) {
        return 0;
    }
    centroid = centroid / static_cast<float>(group.size());
    Vec3 facing = point - centroid;
    facing.y = 0.0f;
    if (lengthSquared(facing) < 1e-6f) {
        facing = kForward;
    }
    const Vec3 forward = normalize(facing);
    const Vec3 right{-forward.z, 0.0f, forward.x};
    const auto count = static_cast<int>(group.size());
    const std::vector<Vec3> slots = formationSlots(point, forward, count, spacing);

    // Front units take the front rows; within a row, left stays left.
    std::sort(group.begin(), group.end(), [&](const Unit& a, const Unit& b) {
        return dot(a.position, forward) > dot(b.position, forward);
    });
    nav.update(world);
    std::size_t next = 0;
    while (next < slots.size()) {
        // Slots of one row share their distance along `forward`.
        std::size_t end = next + 1;
        while (end < slots.size() &&
               std::abs(dot(slots[end] - slots[next], forward)) < spacing * 0.5f) {
            ++end;
        }
        std::sort(group.begin() + static_cast<std::ptrdiff_t>(next),
                  group.begin() + static_cast<std::ptrdiff_t>(end),
                  [&](const Unit& a, const Unit& b) {
                      return dot(a.position, right) < dot(b.position, right);
                  });
        for (std::size_t i = next; i < end; ++i) {
            Vec3 slot = slots[i];
            if (const auto onMesh = nav.nearestPoint(slot, spacing)) {
                slot = *onMesh;
            }
            auto* agent = world.get<NavAgent>(group[i].entity);
            agent->destination = slot;
            agent->moving = true;
        }
        next = end;
    }
    return count;
}

void bindScripts(ScriptEngine& scripts, World& world, NavWorld& nav,
                 std::function<ScreenView()> view) {
    auto teamArg = [](ScriptCall& call, int index) {
        return call.isNil(index) ? std::string("player") : call.string(index);
    };
    scripts.bind("rts", "select", [&world, view, teamArg](ScriptCall& call) {
        const auto x0 = static_cast<float>(call.number(1));
        const auto y0 = static_cast<float>(call.number(2));
        const auto x1 = static_cast<float>(call.number(3));
        const auto y1 = static_cast<float>(call.number(4));
        const bool additive = !call.isNil(5) && call.boolean(5);
        const std::string team = teamArg(call, 6);
        if (!call.failed()) {
            const int n = selectInBox(world, view(), {x0, y0, x1 - x0, y1 - y0}, team, additive);
            call.push(static_cast<double>(n));
        }
    });
    scripts.bind("rts", "unitAt", [&world, view, teamArg](ScriptCall& call) {
        const Vec2 pixel{static_cast<float>(call.number(1)), static_cast<float>(call.number(2))};
        const std::string team = teamArg(call, 3);
        if (!call.failed()) {
            const Entity unit = pickAt(world, view(), pixel, team);
            if (unit.valid()) {
                call.push(unit);
            } else {
                call.pushNil();
            }
        }
    });
    scripts.bind("rts", "selected", [&world, teamArg](ScriptCall& call) {
        const std::string team = teamArg(call, 1);
        if (!call.failed()) {
            call.push(selected(world, team));
        }
    });
    scripts.bind("rts", "move", [&world, &nav, teamArg](ScriptCall& call) {
        const Vec3 point = call.vec3(1);
        const float spacing = call.isNil(2) ? 1.2f : static_cast<float>(call.number(2));
        const std::string team = teamArg(call, 3);
        if (!call.failed()) {
            const int n = moveInFormation(world, nav, selected(world, team), point, spacing);
            call.push(static_cast<double>(n));
        }
    });
    scripts.bind("rts", "stop", [&world, teamArg](ScriptCall& call) {
        const std::string team = teamArg(call, 1);
        if (call.failed()) {
            return;
        }
        for (const Entity e : selected(world, team)) {
            if (auto* agent = world.get<NavAgent>(e)) {
                agent->moving = false;
            }
        }
    });
}

} // namespace splitter::rts
