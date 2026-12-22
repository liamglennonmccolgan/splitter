#include "splitter/scene/SplineCopies.hpp"

#include "render/SplineRings.hpp"
#include "scene/CopyMaker.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/ecs/Hierarchy.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/spline/Spline.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <set>

namespace splitter {

namespace {

/// Most copies one SplineCopies makes, in case a spacing is far too small.
constexpr int kMaxCopies = 4096;
constexpr Vec3 kZ{0.0f, 0.0f, 1.0f};

float dot4(Quat a, Quat b) {
    return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
}

/// The entity's transform relative to its parent, in 3D form.
Transform3D localOf(const World& world, Entity e) {
    Transform3D out;
    if (const auto* l = world.get<LocalTransform3D>(e)) {
        out = {l->position, l->rotation, l->scale};
    } else if (const auto* l2 = world.get<LocalTransform2D>(e)) {
        out.position = {l2->position.x, l2->position.y, 0.0f};
        out.rotation = Quat::axisAngle(kZ, l2->rotation);
        out.scale = {l2->scale.x, l2->scale.y, 1.0f};
    }
    return out;
}

/// A new entity's transform, before it has a parent.
Transform3D ownTransform(const World& world, Entity e) {
    return world.has<Transform2D>(e) || world.has<Transform3D>(e) ? worldTransform3D(world, e)
                                                                  : Transform3D{};
}

void setLocal(World& world, Entity e, const Transform3D& t) {
    if (auto* l = world.get<LocalTransform3D>(e)) {
        *l = {t.position, t.rotation, t.scale};
    } else if (auto* l2 = world.get<LocalTransform2D>(e)) {
        *l2 = {{t.position.x, t.position.y},
               2.0f * std::atan2(t.rotation.z, t.rotation.w),
               {t.scale.x, t.scale.y}};
    }
}

bool samePlace(const Transform3D& a, const Transform3D& b) {
    const float slack = 1e-4f * (1.0f + length(a.position));
    return length(a.position - b.position) <= slack &&
           std::abs(dot4(a.rotation, b.rotation)) > 0.999999f && length(a.scale - b.scale) <= 1e-4f;
}

bool listed(const SplineCopies& c, int index) {
    return std::find(c.removed.begin(), c.removed.end(), static_cast<float>(index)) !=
           c.removed.end();
}

void noteEdits(World& world, Entity owner) {
    std::set<int> present;
    std::vector<Entity> extra;
    for (const Entity child : world.childrenOf(owner)) {
        auto* copy = world.get<SplineCopy>(child);
        if (copy == nullptr) {
            continue;
        }
        if (!present.insert(copy->index).second) {
            extra.push_back(child); // a duplicate: an entity of its own
            continue;
        }
        if (copy->known && !copy->moved && !copy->stayed &&
            !samePlace(localOf(world, child), copy->placed)) {
            copy->moved = copy->stayed = true;
        }
    }
    for (const Entity e : extra) {
        world.remove<SplineCopy>(e);
    }
    auto& c = *world.get<SplineCopies>(owner);
    std::erase_if(c.made, [&](int index) {
        if (present.contains(index)) {
            return false;
        }
        if (!listed(c, index)) {
            c.removed.push_back(static_cast<float>(index));
            std::sort(c.removed.begin(), c.removed.end());
        }
        return true;
    });
    // Copies come last, in order: the order a saved scene loads them in.
    if (auto* node = world.get<detail::HierarchyNode>(owner)) {
        const auto rank = [&](Entity e) {
            const auto* copy = world.get<SplineCopy>(e);
            return copy != nullptr ? copy->index : 0;
        };
        const auto before = [&](Entity a, Entity b) { return rank(a) < rank(b); };
        if (!std::is_sorted(node->children.begin(), node->children.end(), before)) {
            std::stable_sort(node->children.begin(), node->children.end(), before);
        }
    }
}

int copiesOn(const SplineCurve& curve, float spacing, const std::string& name) {
    const float length = curve.length();
    if (length <= 0.0f) {
        return 0;
    }
    const float wanted = std::max(std::round(length / (spacing > 1e-3f ? spacing : 1e-3f)), 1.0f);
    if (wanted > static_cast<float>(kMaxCopies)) {
        log::warn("SplineCopies on '{}': {} copies every {} m is too many; making {}", name, wanted,
                  spacing, kMaxCopies);
    }
    const int gaps = static_cast<int>(std::min(wanted, static_cast<float>(kMaxCopies)));
    // Fence posts: one more than the gaps between them, unless they go around.
    return curve.closed() ? gaps : gaps + 1;
}

/// Where a copy belongs, relative to the owner.
Transform3D placeOf(const SplineCopies& c, const SplineCurve& curve, int index, bool flat,
                    const Transform3D& base) {
    const int gaps = curve.closed() ? c.count : c.count - 1;
    SplineSample s = curve.at(curve.length() * static_cast<float>(index - 1) /
                              static_cast<float>(std::max(gaps, 1)));
    if (c.upright && !flat) {
        const Vec3 level{s.direction.x, 0.0f, s.direction.z};
        s.direction = lengthSquared(level) > 1e-8f ? normalize(level) : kForward;
        s.up = kUp;
    }
    const Quat along =
        flat ? Quat::axisAngle(kZ, std::atan2(s.direction.y, s.direction.x)) : s.rotation();
    Transform3D t;
    t.position = s.position + rotate(along, c.offset + base.position);
    t.rotation = c.orient ? normalize(along * base.rotation) : base.rotation;
    t.scale = base.scale * s.width;
    return t;
}

class Sync {
public:
    Sync(World& world, const PrefabMaker& make) : m_world(world), m_make(make) {}

    void owner(Entity e) {
        noteEdits(m_world, e);
        SplineCopies c = *m_world.get<SplineCopies>(e); // making entities may move it
        const Entity path = findSpline(m_world, e, c.spline);
        const auto* spline = m_world.get<Spline>(path);
        std::uint64_t version = 1;
        if (spline != nullptr && !spline->points.empty() && !c.prefab.empty()) {
            detail::Hash h;
            h.add(c.prefab);
            h.add(c.spacing);
            h.add(c.offset);
            h.add(c.orient);
            h.add(c.upright);
            detail::addSpline(h, m_world, e, path, *spline);
            version = h.value();
        }
        const bool changed = c.version != version;
        if (!changed && !needsWork(e, c)) {
            return;
        }
        const auto curve = version == 1 ? std::nullopt : localSplineCurve(m_world, e, c.spline);
        if (changed) {
            c.count = curve ? copiesOn(*curve, c.spacing, std::string(m_world.nameOf(e))) : 0;
            c.failed = false;
        }
        const bool replace = !c.madeFrom.empty() && c.madeFrom != c.prefab;
        c.version = version;
        c.madeFrom = c.prefab;

        std::map<int, Entity> have;
        const std::vector<Entity> children = m_world.childrenOf(e);
        for (const Entity child : children) {
            const auto* copy = m_world.get<SplineCopy>(child);
            if (copy == nullptr) {
                continue;
            }
            const int index = copy->index;
            if (replace || index < 1 || index > c.count || listed(c, index)) {
                m_world.destroy(child);
            } else {
                have[index] = child;
            }
        }
        std::vector<Entity> fresh;
        for (int index = 1; curve && index <= c.count; ++index) {
            if (const auto found = have.find(index); found != have.end()) {
                follow(e, c, *curve, found->second, changed);
            } else if (!listed(c, index) && !c.failed) {
                if (const Entity made = create(e, c, *curve, index); made.valid()) {
                    have[index] = made;
                    fresh.push_back(made);
                }
            }
        }
        c.made.clear();
        for (const auto& [index, entity] : have) {
            c.made.push_back(index);
        }
        *m_world.get<SplineCopies>(e) = std::move(c);
        updateTransforms(m_world, e);
        noteEdits(m_world, e); // puts them in order
        for (const Entity made : fresh) {
            subtree(made);
        }
    }

private:
    /// Copies can hold rows of their own.
    void subtree(Entity e) {
        if (m_world.has<SplineCopies>(e)) {
            owner(e); // and what it makes
        }
        const std::vector<Entity> children = m_world.childrenOf(e);
        for (const Entity child : children) {
            if (!m_world.has<SplineCopy>(child) || !m_world.has<SplineCopies>(e)) {
                subtree(child);
            }
        }
    }

    /// Whether anything but the path or the settings calls for a change.
    bool needsWork(Entity e, const SplineCopies& c) {
        int present = 0;
        for (const Entity child : m_world.childrenOf(e)) {
            const auto* copy = m_world.get<SplineCopy>(child);
            if (copy == nullptr) {
                continue;
            }
            ++present;
            if (!copy->known || copy->moved != copy->stayed || listed(c, copy->index)) {
                return true;
            }
        }
        int out = 0;
        for (const float index : c.removed) {
            out += index >= 1.0f && index <= static_cast<float>(c.count);
        }
        return !c.failed && present + out < c.count;
    }

    void follow(Entity owner, const SplineCopies& c, const SplineCurve& curve, Entity child,
                bool changed) {
        giveTransform(child, owner);
        auto& copy = *m_world.get<SplineCopy>(child);
        const bool adopted = !copy.known;
        if (adopted) { // from a scene file, or duplicated along with its parent
            const auto* prefab = m_world.get<Prefab>(child);
            copy.base = baseOf(prefab != nullptr ? prefab->path : c.prefab);
            copy.known = true;
        }
        const bool returned = copy.stayed && !copy.moved;
        copy.stayed = copy.moved;
        if (!copy.moved && (changed || adopted || returned)) {
            copy.placed = placeOf(c, curve, copy.index, m_world.has<Transform2D>(child), copy.base);
            setLocal(m_world, child, copy.placed);
        }
    }

    Entity create(Entity owner, SplineCopies& c, const SplineCurve& curve, int index) {
        for (Entity up = m_world.parentOf(owner); up.valid(); up = m_world.parentOf(up)) {
            const auto* outer = m_world.get<SplineCopies>(up);
            if (outer != nullptr && outer->prefab == c.prefab) {
                fail(owner, c, "its prefab would contain itself");
                return kNullEntity;
            }
        }
        std::string error;
        const Entity e = m_make(m_world, c.prefab, error);
        if (!e.valid()) {
            fail(owner, c, error);
            return kNullEntity;
        }
        giveTransform(e, owner);
        SplineCopy copy;
        copy.index = index;
        copy.known = true;
        copy.base = ownTransform(m_world, e);
        copy.placed = placeOf(c, curve, index, m_world.has<Transform2D>(e), copy.base);
        const Transform3D placed = copy.placed;
        m_world.add<SplineCopy>(e, copy);
        m_world.setParent(e, owner, false);
        setLocal(m_world, e, placed);
        return e;
    }

    void giveTransform(Entity e, Entity owner) {
        if (m_world.has<Transform2D>(e) || m_world.has<Transform3D>(e)) {
            return;
        }
        for (Entity up = owner; up.valid(); up = m_world.parentOf(up)) {
            if (m_world.has<Transform2D>(up)) {
                m_world.add<Transform2D>(e);
                break;
            }
        }
        if (!m_world.has<Transform2D>(e)) {
            m_world.add<Transform3D>(e);
        }
        if (m_world.parentOf(e).valid()) {
            m_world.setParent(e, m_world.parentOf(e), false); // gives it a local transform
        }
    }

    void fail(Entity owner, SplineCopies& c, const std::string& why) {
        log::warn("SplineCopies on '{}': {}", m_world.nameOf(owner), why);
        c.failed = true; // said once
    }

    /// A prefab's own transform.
    Transform3D baseOf(const std::string& prefab) {
        const auto [it, first] = m_bases.try_emplace(prefab);
        if (first && !prefab.empty()) {
            World scratch;
            std::string ignored;
            if (const Entity e = m_make(scratch, prefab, ignored); e.valid()) {
                it->second = ownTransform(scratch, e);
            }
        }
        return it->second;
    }

    World& m_world;
    const PrefabMaker& m_make;
    std::map<std::string, Transform3D> m_bases;
};

} // namespace

void syncSplineCopies(World& world, const PrefabMaker& make) {
    Sync sync(world, make);
    for (const Entity e : world.query<SplineCopies>()) {
        if (world.has<SplineCopies>(e)) { // an earlier one may have replaced it
            sync.owner(e);
        }
    }
}

void noteSplineCopyEdits(World& world) {
    for (const Entity e : world.query<SplineCopies>()) {
        noteEdits(world, e);
    }
}

} // namespace splitter
