#include "splitter/ndim/HyperSystem.hpp"

#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/ndim/Components.hpp"
#include "splitter/ndim/Polytope.hpp"

#include <algorithm>
#include <cmath>
#include <optional>

namespace splitter {

void registerNdimComponents(ComponentRegistry& registry) {
    registry.add<HyperShape>("HyperShape")
        .field("shape", &HyperShape::shape)
        .field("size", &HyperShape::size)
        .angles("angles", &HyperShape::angles)
        .angles("spin", &HyperShape::spin)
        .field("offset", &HyperShape::offset)
        .field("projection", &HyperShape::projection)
        .field("viewDistance", &HyperShape::viewDistance)
        .field("slice", &HyperShape::slice)
        .field("showEdges", &HyperShape::showEdges)
        .field("showVertices", &HyperShape::showVertices)
        .field("showFaces", &HyperShape::showFaces)
        .field("edgeRadius", &HyperShape::edgeRadius)
        .field("edgeColor", &HyperShape::edgeColor)
        .field("farEdgeColor", &HyperShape::farEdgeColor)
        .field("vertexColor", &HyperShape::vertexColor)
        .field("faceColor", &HyperShape::faceColor)
        .field("unlit", &HyperShape::unlit)
        .field("visible", &HyperShape::visible);
    registry.add<HyperStructure>("HyperStructure")
        .field("shape", &HyperStructure::shape)
        .field("edgeLength", &HyperStructure::edgeLength)
        .field("observer", &HyperStructure::observer)
        .field("viewCell", &HyperStructure::viewCell)
        .field("viewDepth", &HyperStructure::viewDepth)
        .field("rendering", &HyperStructure::rendering)
        .field("portalDepth", &HyperStructure::portalDepth)
        .field("maxPortalViews", &HyperStructure::maxPortalViews)
        .field("showCells", &HyperStructure::showCells)
        .field("cellColor", &HyperStructure::cellColor)
        .field("edgeRadius", &HyperStructure::edgeRadius);
    registry.add<HyperBody>("HyperBody")
        .field("cell", &HyperBody::cell)
        .field("position", &HyperBody::position)
        .field("rotation", &HyperBody::rotation)
        .field("crossesCells", &HyperBody::crossesCells);
    registry.add<Wormhole>("Wormhole")
        .field("target", &Wormhole::target)
        .field("width", &Wormhole::width)
        .field("height", &Wormhole::height)
        .field("sides", &Wormhole::sides)
        .field("showRim", &Wormhole::showRim)
        .field("rimColor", &Wormhole::rimColor)
        .field("rimRadius", &Wormhole::rimRadius);
}

namespace {

Quat rotationOf(const Mat4& m) {
    return normalize(Quat::fromMatrix(m));
}

Mat4 rigid(Vec3 position, Quat rotation) {
    return Mat4::trs(position, rotation, {1.0f, 1.0f, 1.0f});
}

bool nearlyIdentity(const Mat4& m) {
    const Mat4 id = Mat4::identity();
    for (std::size_t i = 0; i < 16; ++i) {
        if (std::abs(m.m[i] - id.m[i]) > 1e-5f) {
            return false;
        }
    }
    return true;
}

float wrapAngle(float a) {
    constexpr float kTwoPi = 2.0f * kPi;
    a = std::fmod(a + kPi, kTwoPi);
    if (a < 0.0f) {
        a += kTwoPi;
    }
    return a - kPi;
}

} // namespace

void HyperSystem::reset() {
    m_space.reset();
    m_shapeName.clear();
    m_edgeLength = 0.0f;
    m_structure = kNullEntity;
    m_viewCell = 0;
    m_viewDepth = -1;
    m_placements.clear();
    m_placementOfCell.clear();
    m_bodies.clear();
    m_wormholes.clear();
    m_wormholeMouths.clear();
    m_free.clear();
}

HyperStepResult HyperSystem::step(World& world, float dt) {
    return update(world, dt, true);
}

void HyperSystem::sync(World& world) {
    update(world, 0.0f, false);
}

void HyperSystem::refreshSpace(World& world) {
    Entity found = kNullEntity;
    world.each<HyperStructure>([&](Entity e, HyperStructure&) {
        if (!found.valid()) {
            found = e;
        }
    });
    if (!found.valid()) {
        if (m_space) {
            reset();
        }
        return;
    }
    const HyperStructure& hs = *world.get<HyperStructure>(found);
    if (m_space && found == m_structure && hs.shape == m_shapeName &&
        hs.edgeLength == m_edgeLength) {
        return;
    }
    reset();
    m_structure = found;
    m_shapeName = hs.shape;
    m_edgeLength = hs.edgeLength;
    if (auto shape = ndim::shapes::shared(hs.shape)) {
        if (auto built = ndim::HyperSpace::build(*shape, std::max(hs.edgeLength, 0.001f))) {
            m_space = std::make_unique<ndim::HyperSpace>(std::move(*built));
        }
    }
}

void HyperSystem::layout(std::uint32_t center, int depth) {
    m_viewCell = center;
    m_viewDepth = depth;
    m_placements = m_space->unfold(center, depth);
    m_placementOfCell.assign(m_space->cellCount(), -1);
    for (std::size_t i = 0; i < m_placements.size(); ++i) {
        m_placementOfCell[m_placements[i].cell] = static_cast<int>(i);
    }
}

bool HyperSystem::cellShown(std::uint32_t cell) const {
    if (!m_space) {
        return cell == 0; // an ordinary 3D world is one boundless cell
    }
    return cell < m_placementOfCell.size() && m_placementOfCell[cell] >= 0;
}

Mat4 HyperSystem::cellToWorld(std::uint32_t cell) const {
    if (!m_space) {
        return Mat4::identity();
    }
    if (cellShown(cell)) {
        return m_placements[static_cast<std::size_t>(m_placementOfCell[cell])].transform;
    }
    // Parked: each hidden cell gets its own spot far below and out of sight,
    // so bodies in it still meet each other but nothing else.
    float spacing = 10.0f;
    if (m_space && cell < m_space->cellCount()) {
        spacing = 4.0f * m_space->cell(cell).circumradius + 10.0f;
    }
    const auto column = static_cast<float>(cell % 16);
    const auto row = static_cast<float>(cell / 16);
    return Mat4::translation({column * spacing, -100.0f * spacing, row * spacing});
}

bool HyperSystem::place(World& world, Entity entity, std::uint32_t cell, Vec3 position,
                        std::optional<Quat> rotation) {
    if (!m_space || cell >= m_space->cellCount() || !world.alive(entity)) {
        return false;
    }
    HyperBody& hb =
        world.has<HyperBody>(entity) ? *world.get<HyperBody>(entity) : world.add<HyperBody>(entity);
    hb.cell = static_cast<int>(cell);
    hb.position = position;
    if (rotation) {
        hb.rotation = *rotation;
    }
    if (!world.has<Transform3D>(entity)) {
        world.add<Transform3D>(entity);
    }
    Transform3D& t = *world.get<Transform3D>(entity);
    const Mat4 m = cellToWorld(cell);
    t.position = transformPoint(m, hb.position);
    t.rotation = normalize(rotationOf(m) * hb.rotation);
    m_bodies[entity.toBits()] = {t.position, t.rotation, hb.cell, hb.position, hb.rotation};
    return true;
}

HyperStepResult HyperSystem::update(World& world, float dt, bool allowCrossing) {
    HyperStepResult result;

    if (dt > 0.0f) {
        world.each<HyperShape>([&](Entity, HyperShape& shape) {
            if (shape.spin.empty()) {
                return;
            }
            if (shape.angles.size() < shape.spin.size()) {
                shape.angles.resize(shape.spin.size(), 0.0f);
            }
            for (std::size_t i = 0; i < shape.spin.size(); ++i) {
                shape.angles[i] = wrapAngle(shape.angles[i] + shape.spin[i] * dt);
            }
        });
    }

    refreshSpace(world);
    if (!m_space) {
        updateBorderless(world, allowCrossing, result);
        return result;
    }
    if (m_space->cellCount() == 0) {
        m_wormholes.clear();
        m_wormholeMouths.clear();
        return result;
    }
    HyperStructure& hs = *world.get<HyperStructure>(m_structure);
    const auto cellCount = static_cast<int>(m_space->cellCount());
    const int depth = std::max(hs.viewDepth, 0);
    if (m_placements.empty() || depth != m_viewDepth ||
        (hs.viewCell != static_cast<int>(m_viewCell) && hs.observer.empty())) {
        layout(static_cast<std::uint32_t>(std::clamp(hs.viewCell, 0, cellCount - 1)), depth);
    }

    // Pass 1: where each body is in its own cell, crossing faces as needed.
    struct Pending {
        Entity entity;
        Transform3D before;
        bool known = false;
        int crossings = 0;
    };
    std::vector<Pending> pending;
    for (Entity e : world.query<HyperBody>()) {
        if (!world.has<Transform3D>(e)) {
            world.add<Transform3D>(e);
        }
        HyperBody& hb = *world.get<HyperBody>(e);
        const Transform3D& t = *world.get<Transform3D>(e);
        hb.cell = std::clamp(hb.cell, 0, cellCount - 1);
        Pending p{e, t, false, 0};
        // Where the body was last step, so crossings follow the path it took.
        std::optional<Vec3> from;
        const auto found = m_bodies.find(e.toBits());
        if (found != m_bodies.end()) {
            const BodyRecord& rec = found->second;
            p.known = true;
            const bool bodyEdited = hb.cell != rec.cell || !(hb.position == rec.localPosition) ||
                                    !(hb.rotation == rec.localRotation);
            const bool moved =
                !(t.position == rec.worldPosition) || !(t.rotation == rec.worldRotation);
            if (!bodyEdited && moved) {
                const Mat4 toLocal = inverse(cellToWorld(static_cast<std::uint32_t>(rec.cell)));
                hb.position = transformPoint(toLocal, t.position);
                hb.rotation = normalize(rotationOf(toLocal) * t.rotation);
            }
            if (hb.cell == rec.cell) {
                from = rec.localPosition;
            }
        }
        if (allowCrossing && hb.crossesCells) {
            const auto cell = static_cast<std::uint32_t>(hb.cell);
            // A mouth never passes through a wormhole (it would meet itself).
            const bool mouth = world.has<Wormhole>(e);
            const ndim::HyperLocation loc =
                !from   ? m_space->move(cell, hb.position, hb.rotation)
                : mouth ? m_space->move(cell, *from, hb.position, hb.rotation)
                        : ndim::moveThrough(*m_space, m_wormholes, cell, *from, hb.position,
                                            hb.rotation);
            hb.cell = static_cast<int>(loc.cell);
            hb.position = loc.position;
            hb.rotation = loc.rotation;
            p.crossings = loc.crossings;
        }
        pending.push_back(p);
    }

    // The observer's cell becomes the center of the world.
    Entity observer = kNullEntity;
    if (!hs.observer.empty()) {
        observer = world.findByName(hs.observer);
        if (const HyperBody* hb = world.get<HyperBody>(observer)) {
            if (hb->cell != static_cast<int>(m_viewCell)) {
                layout(static_cast<std::uint32_t>(hb->cell), depth);
                result.rebased = true;
            }
        }
    }
    hs.viewCell = static_cast<int>(m_viewCell);

    // Pass 2: where each body appears from the view cell.
    for (const Pending& p : pending) {
        if (!world.alive(p.entity)) {
            continue;
        }
        const HyperBody& hb = *world.get<HyperBody>(p.entity);
        Transform3D& t = *world.get<Transform3D>(p.entity);
        const Mat4 m = cellToWorld(static_cast<std::uint32_t>(hb.cell));
        t.position = transformPoint(m, hb.position);
        t.rotation = normalize(rotationOf(m) * hb.rotation);
        m_bodies[p.entity.toBits()] = {t.position, t.rotation, hb.cell, hb.position, hb.rotation};
        if (p.known && (p.crossings > 0 || result.rebased)) {
            const Mat4 jump = rigid(t.position, t.rotation) *
                              inverse(rigid(p.before.position, p.before.rotation));
            if (!nearlyIdentity(jump)) {
                result.jumps.push_back({p.entity, jump});
            }
            if (p.entity == observer) {
                result.observerJumped = true;
                result.observerJump = jump;
                if (result.rebased) {
                    result.rebase = jump;
                }
            }
        }
    }

    rebuildWormholes(world);

    // Forget bodies that are gone.
    for (auto it = m_bodies.begin(); it != m_bodies.end();) {
        const Entity e = Entity::fromBits(it->first);
        if (!world.alive(e) || !world.has<HyperBody>(e)) {
            it = m_bodies.erase(it);
        } else {
            ++it;
        }
    }
    return result;
}

Entity HyperSystem::observer(const World& world) const {
    if (m_space) {
        const HyperStructure* hs = world.get<HyperStructure>(m_structure);
        return hs != nullptr && !hs->observer.empty() ? world.findByName(hs->observer)
                                                      : kNullEntity;
    }
    return m_followed;
}

void HyperSystem::updateBorderless(World& world, bool allowCrossing, HyperStepResult& result) {
    // An ordinary 3D world: one boundless cell whose frame is the world.
    // Root entities that move through a mouth come out of the other.
    for (Entity e : world.query<Transform3D>()) {
        if (world.parentOf(e).valid() || world.has<Wormhole>(e)) {
            continue;
        }
        Transform3D& t = *world.get<Transform3D>(e);
        const auto found = m_free.find(e.toBits());
        if (allowCrossing && found != m_free.end() && !m_wormholes.empty() &&
            !(t.position == found->second)) {
            const ndim::HyperLocation loc =
                ndim::moveThrough(m_wormholes, found->second, t.position, t.rotation);
            if (loc.crossings > 0) {
                t.position = loc.position;
                t.rotation = loc.rotation;
                result.jumps.push_back({e, loc.jump});
                if (e == m_followed) {
                    result.observerJumped = true;
                    result.observerJump = loc.jump;
                }
            }
        }
        m_free[e.toBits()] = t.position;
    }
    for (auto it = m_free.begin(); it != m_free.end();) {
        const Entity e = Entity::fromBits(it->first);
        if (!world.alive(e) || !world.has<Transform3D>(e)) {
            it = m_free.erase(it);
        } else {
            ++it;
        }
    }
    rebuildWormholes(world);
}

void HyperSystem::rebuildWormholes(World& world) {
    m_wormholes.clear();
    m_wormholeMouths.clear();
    const int cellCount = m_space ? static_cast<int>(m_space->cellCount()) : 1;
    // Where a mouth is: its HyperBody in a hyperspace, its Transform3D (in
    // the one boundless cell) in an ordinary world.
    struct Place {
        int cell = 0;
        Vec3 position;
        Quat rotation;
    };
    auto placeOf = [&](Entity e) -> std::optional<Place> {
        if (m_space) {
            const HyperBody* hb = world.get<HyperBody>(e);
            if (hb == nullptr || hb->cell < 0 || hb->cell >= cellCount) {
                return std::nullopt;
            }
            return Place{hb->cell, hb->position, normalize(hb->rotation)};
        }
        const Transform3D* t = world.get<Transform3D>(e);
        if (t == nullptr) {
            return std::nullopt;
        }
        return Place{0, t->position, normalize(t->rotation)};
    };
    std::vector<Entity> paired;
    auto isPaired = [&](Entity e) {
        return std::find(paired.begin(), paired.end(), e) != paired.end();
    };
    world.each<Wormhole>([&](Entity e, Wormhole& mouth) {
        if (mouth.target.empty() || isPaired(e)) {
            return;
        }
        const Entity other = world.findByName(mouth.target);
        if (!other.valid() || other == e || !world.has<Wormhole>(other) || isPaired(other)) {
            return;
        }
        const auto a = placeOf(e);
        const auto b = placeOf(other);
        if (!a || !b) {
            return;
        }
        m_wormholes.push_back(
            ndim::makeWormhole(static_cast<std::uint32_t>(a->cell), rigid(a->position, a->rotation),
                               static_cast<std::uint32_t>(b->cell), rigid(b->position, b->rotation),
                               ndim::wormholeWindow(mouth.width, mouth.height, mouth.sides)));
        m_wormholeMouths.push_back({e, other});
        paired.push_back(e);
        paired.push_back(other);
    });
}

const ndim::Wormhole* HyperSystem::wormholeOf(Entity mouth, std::size_t* end) const {
    for (std::size_t i = 0; i < m_wormholeMouths.size(); ++i) {
        for (std::size_t k = 0; k < 2; ++k) {
            if (m_wormholeMouths[i][k] == mouth) {
                if (end != nullptr) {
                    *end = k;
                }
                return &m_wormholes[i];
            }
        }
    }
    return nullptr;
}

} // namespace splitter
