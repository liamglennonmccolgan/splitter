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
#include "json/Json.hpp"

#include <algorithm>
#include <cmath>

namespace splitter {

namespace {

float yawOf(Vec3 forward) {
    return std::atan2(-forward.x, -forward.z);
}

json::Value toJson(const ndim::VecN& v) {
    json::Value a = json::Value::array();
    for (double c : v.values()) {
        a.push_back(c);
    }
    return a;
}

/// An array of numbers at `index` as a point; empty if it is not one.
ndim::VecN pointArg(ScriptCall& call, int index) {
    const auto parsed = json::parse(call.json(index));
    ndim::VecN v;
    if (!parsed || !parsed->is_array()) {
        return v;
    }
    std::vector<double> values;
    for (const auto& item : *parsed) {
        if (!item.is_number()) {
            return v;
        }
        values.push_back(item.get<double>());
    }
    return ndim::VecN(std::move(values));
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
    if (!result.observerJumped) {
        return;
    }
    // Cameras live outside the hyperspace but look at it from the observer:
    // turn them with it (through a face the whole world turns; through a
    // wormhole only the observer moves) so the view does not jump.
    const Quat q = normalize(Quat::fromMatrix(result.observerJump));
    const float yawDelta = yawOf(rotate(q, kForward));
    m_world.each<FirstPersonCamera>([&](Entity, FirstPersonCamera& rig) {
        const Vec3 f = rotate(q, rotate(Quat::fromEuler({rig.pitch, rig.yaw, 0.0f}), kForward));
        rig.yaw = yawOf(f);
        rig.pitch = std::clamp(std::asin(clamp(f.y, -1.0f, 1.0f)), -rig.pitchLimit, rig.pitchLimit);
    });
    m_world.each<OrbitCamera>([&](Entity, OrbitCamera& rig) {
        rig.focus = transformPoint(result.observerJump, rig.focus);
        rig.yaw += yawDelta;
    });
    m_world.each<RtsCamera>([&](Entity, RtsCamera& rig) {
        rig.focus = transformPoint(result.observerJump, rig.focus);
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
        json::Value out;
        out["dimension"] = shape->dimension;
        out["rank"] = shape->rank;
        json::Value vertices = json::Value::array();
        for (const ndim::VecN& v : shape->vertices) {
            vertices.push_back(toJson(v));
        }
        out["vertices"] = std::move(vertices);
        json::Value edges = json::Value::array();
        for (const auto& [a, b] : shape->edges()) {
            edges.push_back({a + 1, b + 1});
        }
        out["edges"] = std::move(edges);
        json::Value counts = json::Value::array();
        for (std::size_t k = 0; k <= shape->rank; ++k) {
            counts.push_back(shape->count(k));
        }
        out["counts"] = std::move(counts);
        call.pushJson(out.dump());
    });
    s.bind("ndim", "planes", [](ScriptCall& call) {
        const auto n = static_cast<std::size_t>(std::clamp(call.number(1), 0.0, 10.0));
        json::Value names = json::Value::array();
        for (std::size_t i = 0; i < ndim::planeCount(n); ++i) {
            const auto [a, b] = ndim::planeAxes(n, i);
            names.push_back(ndim::axisName(a) + ndim::axisName(b));
        }
        call.pushJson(names.dump());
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
        json::Value out = json::Value::array();
        for (const ndim::CellPortal& p : space->cell(*cell).portals) {
            out.push_back(p.neighbor);
        }
        call.pushJson(out.dump());
    });
    s.bind("ndim", "path", [needSpace, cellArg](ScriptCall& call) {
        const ndim::HyperSpace* space = needSpace(call);
        const auto from = space ? cellArg(call, *space, 1) : std::nullopt;
        const auto to = from ? cellArg(call, *space, 2) : std::nullopt;
        if (!to) {
            return;
        }
        json::Value out = json::Value::array();
        for (std::uint32_t c : space->path(*from, *to)) {
            out.push_back(c);
        }
        call.pushJson(out.dump());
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
        const ndim::VecN point = pointArg(call, 1);
        if (point.size() != space->rank()) {
            call.fail("ndim.locate needs a point with " + std::to_string(space->rank()) +
                      " coordinates");
            return;
        }
        const auto [cell, local] = space->locate(point);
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
        call.pushJson(
            toJson(space->toGlobal(static_cast<std::uint32_t>(hb->cell), hb->position)).dump());
    });
    s.bind("ndim", "throat", [&hyper](ScriptCall& call) {
        // Works in an ordinary 3D world too: the fold runs along an unseen
        // fourth axis (see ndim::wormholeThroat).
        const ndim::HyperSpace* space = hyper.space();
        std::size_t end = 0;
        const ndim::Wormhole* wormhole = hyper.wormholeOf(call.entity(1), &end);
        if (wormhole == nullptr) {
            call.pushNil();
            return;
        }
        const double samples = call.argCount() >= 2 ? call.number(2) : 32.0;
        const auto count = static_cast<std::size_t>(std::clamp(samples, 2.0, 1024.0));
        std::vector<ndim::VecN> points = space != nullptr
                                             ? ndim::wormholeThroat(*space, *wormhole, count)
                                             : ndim::wormholeThroat(*wormhole, count);
        if (end == 1) {
            std::reverse(points.begin(), points.end()); // from this mouth to the other
        }
        json::Value out = json::Value::array();
        for (const ndim::VecN& p : points) {
            out.push_back(toJson(p));
        }
        call.pushJson(out.dump());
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
