// The Game's side of N-dimensional geometry: the `ndim` Lua module, and
// carrying velocities and cameras along when bodies cross hyperspace cells.

#include "splitter/camera/CameraRigs.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ndim/Components.hpp"
#include "splitter/ndim/HyperSystem.hpp"
#include "splitter/ndim/Polytope.hpp"
#include "splitter/ndim/Projection.hpp"
#include "splitter/physics/Physics.hpp"
#include "splitter/runtime/Game.hpp"
#include "splitter/script/ScriptEngine.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace splitter {

namespace {

float yawOf(Vec3 forward) {
    return std::atan2(-forward.x, -forward.z);
}

} // namespace

void Game::applyHyperStep(const HyperStepResult& result) {
    for (const HyperJump& jump : result.jumps) {
        const Quat q = normalize(Quat::fromMatrix(jump.jump));
        if (auto* rb = m_world.get<RigidBody>(jump.entity)) {
            rb->velocity = rotate(q, rb->velocity);
        }
        if (auto* cc = m_world.get<CharacterController>(jump.entity)) {
            cc->velocity = rotate(q, cc->velocity);
            cc->move = rotate(q, cc->move);
        }
    }
    if (!result.rebased) {
        return;
    }
    // Cameras live outside the hyperspace but look at it from the observer:
    // turn them with the world so the view does not jump.
    const Quat q = normalize(Quat::fromMatrix(result.rebase));
    const float yawDelta = yawOf(rotate(q, kForward));
    m_world.each<FirstPersonCamera>([&](Entity, FirstPersonCamera& rig) {
        const Vec3 f = rotate(q, rotate(Quat::fromEuler({rig.pitch, rig.yaw, 0.0f}), kForward));
        rig.yaw = yawOf(f);
        rig.pitch = std::clamp(std::asin(clamp(f.y, -1.0f, 1.0f)), -rig.pitchLimit, rig.pitchLimit);
    });
    m_world.each<OrbitCamera>([&](Entity, OrbitCamera& rig) {
        rig.focus = transformPoint(result.rebase, rig.focus);
        rig.yaw += yawDelta;
    });
    m_world.each<RtsCamera>([&](Entity, RtsCamera& rig) {
        rig.focus = transformPoint(result.rebase, rig.focus);
        rig.yaw += yawDelta;
    });
}

void Game::bindNdimScripts() {
    ScriptEngine& s = *m_scripts;
    HyperSystem& hyper = *m_hyper;

    auto needSpace = [&hyper](ScriptCall& call) -> const ndim::HyperSpace* {
        const ndim::HyperSpace* space = hyper.space();
        if (space == nullptr) {
            call.fail("no hyperspace: add a HyperStructure with a rank 3 or 4 shape");
        }
        return space;
    };
    auto cellArg = [](ScriptCall& call, const ndim::HyperSpace& space,
                      int index) -> std::optional<std::uint32_t> {
        const double c = call.number(index);
        if (c < 0.0 || c >= static_cast<double>(space.cellCount()) || c != std::floor(c)) {
            call.fail("no cell " + std::to_string(c));
            return std::nullopt;
        }
        return static_cast<std::uint32_t>(c);
    };

    // --- Geometry -------------------------------------------------------------------
    s.bind("ndim", "shape", [](ScriptCall& call) {
        const auto shape = ndim::shapes::shared(call.string(1));
        if (!shape || shape->empty()) {
            call.pushNil();
            return;
        }
        ScriptTable out = call.pushTable();
        out.set("dimension", shape->dimension);
        out.set("rank", shape->rank);
        out.set("vertices", [&] {
            call.pushList(shape->vertices.size(),
                          [&](std::size_t i) { call.push(shape->vertices[i].values()); });
        });
        const auto& edges = shape->edges();
        out.set("edges", [&] {
            call.pushList(edges.size(), [&](std::size_t i) {
                const std::array ends{edges[i].first + 1, edges[i].second + 1};
                call.pushList(ends.size(), [&](std::size_t end) { call.push(ends[end]); });
            });
        });
        out.set("counts", [&] {
            call.pushList(shape->rank + 1, [&](std::size_t k) { call.push(shape->count(k)); });
        });
    });
    s.bind("ndim", "planes", [](ScriptCall& call) {
        const auto n = static_cast<std::size_t>(std::clamp(call.number(1), 0.0, 10.0));
        call.pushList(ndim::planeCount(n), [&](std::size_t i) {
            const auto [a, b] = ndim::planeAxes(n, i);
            call.push(ndim::axisName(a) + ndim::axisName(b));
        });
    });
    s.bind("ndim", "rotate", [this](ScriptCall& call) {
        const Entity e = call.entity(1);
        const std::string planeName = call.string(2);
        const double radians = call.number(3);
        auto* hs = m_world.get<HyperShape>(e);
        const auto shape = hs != nullptr ? ndim::shapes::shared(hs->shape) : nullptr;
        const auto plane = ndim::parsePlane(planeName);
        if (hs == nullptr || !shape || !plane) {
            call.fail("ndim.rotate needs an entity with a HyperShape and a plane such as \"xw\"");
            return;
        }
        auto [a, b] = *plane;
        double sign = 1.0;
        if (a > b) {
            std::swap(a, b);
            sign = -1.0;
        }
        const std::size_t n = shape->dimension;
        for (std::size_t i = 0; i < ndim::planeCount(n); ++i) {
            if (ndim::planeAxes(n, i) == std::pair{a, b}) {
                if (hs->angles.size() <= i) {
                    hs->angles.resize(i + 1, 0.0f);
                }
                hs->angles[i] += static_cast<float>(sign * radians);
                return;
            }
        }
        call.fail("the shape has no plane " + planeName);
    });

    // --- Hyperspace -----------------------------------------------------------------
    s.bind("ndim", "cellCount", [&hyper](ScriptCall& call) {
        call.push(static_cast<double>(hyper.space() ? hyper.space()->cellCount() : 0));
    });
    s.bind("ndim", "viewCell",
           [&hyper](ScriptCall& call) { call.push(static_cast<double>(hyper.viewCell())); });
    s.bind("ndim", "cell", [this](ScriptCall& call) {
        const HyperBody* hb = m_world.get<HyperBody>(call.entity(1));
        if (hb == nullptr) {
            call.pushNil();
        } else {
            call.push(static_cast<double>(hb->cell));
        }
    });
    s.bind("ndim", "shown", [&hyper](ScriptCall& call) {
        const double c = call.number(1);
        call.push(c >= 0.0 && hyper.cellShown(static_cast<std::uint32_t>(c)));
    });
    s.bind("ndim", "neighbors", [needSpace, cellArg](ScriptCall& call) {
        const ndim::HyperSpace* space = needSpace(call);
        const auto cell = space ? cellArg(call, *space, 1) : std::nullopt;
        if (!cell) {
            return;
        }
        const auto& portals = space->cell(*cell).portals;
        call.pushList(portals.size(), [&](std::size_t i) { call.push(portals[i].neighbor); });
    });
    s.bind("ndim", "path", [needSpace, cellArg](ScriptCall& call) {
        const ndim::HyperSpace* space = needSpace(call);
        const auto from = space ? cellArg(call, *space, 1) : std::nullopt;
        const auto to = from ? cellArg(call, *space, 2) : std::nullopt;
        if (!to) {
            return;
        }
        const auto path = space->path(*from, *to);
        call.pushList(path.size(), [&](std::size_t i) { call.push(path[i]); });
    });
    s.bind("ndim", "portal", [needSpace, cellArg](ScriptCall& call) {
        const ndim::HyperSpace* space = needSpace(call);
        const auto from = space ? cellArg(call, *space, 1) : std::nullopt;
        const auto to = from ? cellArg(call, *space, 2) : std::nullopt;
        if (!to) {
            return;
        }
        if (const ndim::CellPortal* p = space->portal(*from, *to)) {
            call.push(p->center);
            call.push(p->normal);
        } else {
            call.pushNil();
        }
    });
    s.bind("ndim", "place", [this, needSpace, cellArg](ScriptCall& call) {
        const Entity e = call.entity(1);
        const ndim::HyperSpace* space = needSpace(call);
        const auto cell = space ? cellArg(call, *space, 2) : std::nullopt;
        if (!cell) {
            return;
        }
        const Vec3 position = call.isNil(3) ? Vec3{} : call.vec3(3);
        const std::optional<Quat> rotation =
            call.isNil(4) ? std::nullopt : std::optional<Quat>(call.quat(4));
        if (!m_hyper->place(m_world, e, *cell, position, rotation)) {
            call.fail("ndim.place: not a live entity");
        }
    });
    s.bind("ndim", "locate", [needSpace](ScriptCall& call) {
        const ndim::HyperSpace* space = needSpace(call);
        if (space == nullptr) {
            return;
        }
        const std::vector<double> point = call.numbers(1);
        if (call.failed()) {
            return;
        }
        if (point.size() != space->rank() ||
            !std::ranges::all_of(point, [](double c) { return std::isfinite(c); })) {
            call.fail("ndim.locate needs a point with " + std::to_string(space->rank()) +
                      " coordinates");
            return;
        }
        const auto [cell, local] = space->locate(ndim::VecN(point));
        call.push(static_cast<double>(cell));
        call.push(local);
    });
    s.bind("ndim", "position", [this, needSpace](ScriptCall& call) {
        const HyperBody* hb = m_world.get<HyperBody>(call.entity(1));
        const ndim::HyperSpace* space = needSpace(call);
        if (space == nullptr) {
            return;
        }
        if (hb == nullptr || hb->cell < 0 ||
            static_cast<std::size_t>(hb->cell) >= space->cellCount()) {
            call.pushNil();
            return;
        }
        call.push(space->toGlobal(static_cast<std::uint32_t>(hb->cell), hb->position).values());
    });
    s.bind("ndim", "toWorld", [&hyper, needSpace, cellArg](ScriptCall& call) {
        const ndim::HyperSpace* space = needSpace(call);
        const auto cell = space ? cellArg(call, *space, 1) : std::nullopt;
        if (!cell) {
            return;
        }
        call.push(transformPoint(hyper.cellToWorld(*cell), call.vec3(2)));
    });
    s.bind("ndim", "toCell", [&hyper, needSpace, cellArg](ScriptCall& call) {
        const ndim::HyperSpace* space = needSpace(call);
        const auto cell = space ? cellArg(call, *space, 1) : std::nullopt;
        if (!cell) {
            return;
        }
        call.push(transformPoint(inverse(hyper.cellToWorld(*cell)), call.vec3(2)));
    });
}

} // namespace splitter
