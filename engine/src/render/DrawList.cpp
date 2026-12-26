#include "render/DrawList.hpp"

#include "splitter/core/Parallel.hpp"

#include <algorithm>
#include <bit>

namespace splitter::detail {

namespace {

/// Draws culled in one piece of the parallel loop.
constexpr std::size_t kCullBlock = 2048;
/// Fewer box tests than this are not worth waking other threads for.
constexpr std::size_t kWorthThreads = 4096;

class Hash {
public:
    void add(std::uint32_t value) {
        m_value = (m_value ^ value) * 0x9E3779B97F4A7C15ull;
        m_value ^= m_value >> 32;
    }
    void add(int value) { add(static_cast<std::uint32_t>(value)); }
    void add(bool value) { add(value ? 1u : 0u); }
    /// 0 and -0 are equal, so they need the same hash.
    void add(float value) { add(std::bit_cast<std::uint32_t>(value + 0.0f)); }
    [[nodiscard]] std::uint64_t value() const { return m_value; }

private:
    std::uint64_t m_value = 0xCBF29CE484222325ull;
};

/// True when the box lies entirely on the negative side of one of the planes.
bool outsideRegion(const ClipRegion3D& region, const std::array<float, 6>& box) {
    return std::ranges::any_of(region.planes, [&](const Plane& p) {
        // The corner farthest along the plane's normal.
        const Vec3 corner{box[p.normal.x >= 0.0f ? 3 : 0], box[p.normal.y >= 0.0f ? 4 : 1],
                          box[p.normal.z >= 0.0f ? 5 : 2]};
        return p.distanceTo(corner) < 0.0f;
    });
}

} // namespace

bool DrawList::Group::sameAs(const Group& other) const {
    return hash == other.hash && mesh == other.mesh && transparent == other.transparent &&
           clipRegion == other.clipRegion && morphPalette == other.morphPalette &&
           scatter == other.scatter && surface == other.surface;
}

std::uint64_t DrawList::hashOf(const Group& g) {
    const Surface3D& s = g.surface;
    Hash h;
    h.add(g.mesh);
    h.add(g.transparent);
    h.add(g.clipRegion);
    h.add(g.morphPalette);
    h.add(g.scatter);
    h.add(s.texture);
    h.add(s.normalTexture);
    h.add(s.metallicRoughnessTexture);
    h.add(s.specular);
    h.add(s.pbr.metallic);
    h.add(s.pbr.roughness);
    h.add(s.pbr.emissive.x);
    h.add(s.pbr.emissive.y);
    h.add(s.pbr.emissive.z);
    h.add(s.pbr.alphaCutoff);
    h.add(s.uvScale.x);
    h.add(s.uvScale.y);
    h.add(s.groundLayer);
    return h.value(); // what is left rarely tells two surfaces apart; sameAs() does
}

void DrawList::Groups::clear() {
    list.clear();
    std::fill(slots.begin(), slots.end(), kNone);
}

void DrawList::Groups::grow() {
    slots.assign(std::max<std::size_t>(slots.size() * 2, 64), kNone);
    const std::size_t mask = slots.size() - 1;
    for (std::size_t i = 0; i < list.size(); ++i) {
        std::size_t at = static_cast<std::size_t>(list[i].hash) & mask;
        while (slots[at] != kNone) {
            at = (at + 1) & mask;
        }
        slots[at] = static_cast<std::uint32_t>(i);
    }
}

std::uint32_t DrawList::Groups::find(const Group& group) {
    if ((list.size() + 1) * 2 > slots.size()) {
        grow();
    }
    const std::size_t mask = slots.size() - 1;
    std::size_t at = static_cast<std::size_t>(group.hash) & mask;
    for (; slots[at] != kNone; at = (at + 1) & mask) {
        if (list[slots[at]].sameAs(group)) {
            return slots[at];
        }
    }
    slots[at] = static_cast<std::uint32_t>(list.size());
    list.push_back(group);
    return slots[at];
}

void DrawList::clear() {
    m_boxes.clear();
    m_items.clear();
    m_instances.clear();
    m_groups.clear();
    m_shadowGroups.clear();
    m_palettes.clear();
    m_morphs.clear();
}

int DrawList::addPalette(std::vector<Mat4> joints, std::vector<float> morphs) {
    m_palettes.push_back(std::move(joints));
    m_morphs.push_back(std::move(morphs));
    return static_cast<int>(m_palettes.size() - 1);
}

void DrawList::add(const Draw& draw, const Surface3D& surface) {
    Group group;
    group.mesh = draw.mesh;
    group.surface = surface;
    group.transparent = draw.instance.color.a < 0.999f && !surface.liquid;
    group.clipRegion = draw.clipRegion;
    group.scatter = draw.scatter;
    if (draw.palette >= 0 && !m_morphs[static_cast<std::size_t>(draw.palette)].empty()) {
        group.morphPalette = draw.palette;
    }
    group.hash = hashOf(group);
    Item item;
    item.group = m_groups.find(group);
    item.clipRegion = draw.clipRegion;
    item.palette = draw.palette;
    item.scatter = draw.scatter;
    item.triangles = static_cast<std::uint32_t>(draw.triangles);
    if (draw.castShadows && draw.clipRegion == 0 && draw.instance.color.a >= 0.999f &&
        surface.groundLayer <= 0) {
        std::uint32_t& shadow = m_groups.list[item.group].shadowGroup;
        if (shadow == kNone) {
            // Shadows need only the shape: draws share a batch whatever their colors,
            // unless a texture cuts holes in them.
            group.surface = {};
            if (surface.pbr.alphaCutoff > 0.0f) {
                group.surface.texture = surface.texture;
                group.surface.uvScale = surface.uvScale;
                group.surface.pbr.alphaCutoff = surface.pbr.alphaCutoff;
                group.surface.pbr.clampTexture = surface.pbr.clampTexture;
            }
            group.transparent = false;
            group.hash = hashOf(group);
            shadow = m_shadowGroups.find(group);
        }
        item.shadowGroup = shadow;
    }
    const Aabb& b = draw.bounds;
    // An empty box is outside every plane.
    m_boxes.push_back(b.empty() ? Box{1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f}
                                : Box{b.min.x, b.min.y, b.min.z, b.max.x, b.max.y, b.max.z});
    m_items.push_back(item);
    m_instances.push_back(draw.instance);
}

void DrawList::cull(const View& view, const Frame3D* clipping, std::size_t begin, std::size_t end,
                    std::vector<std::uint32_t>& visible) const {
    /// A plane, and which numbers of a box make its corner farthest along the normal.
    struct Side {
        float x, y, z, distance;
        std::size_t cornerX, cornerY, cornerZ;
    };
    std::array<Side, 6> sides{};
    for (std::size_t i = 0; i < sides.size(); ++i) {
        const Plane& p = view.frustum.planes[i];
        sides[i] = {p.normal.x,
                    p.normal.y,
                    p.normal.z,
                    p.d,
                    p.normal.x >= 0.0f ? 3u : 0u,
                    p.normal.y >= 0.0f ? 4u : 1u,
                    p.normal.z >= 0.0f ? 5u : 2u};
    }
    const Box* boxes = m_boxes.data();
    const Item* items = m_items.data();
    for (std::size_t i = begin; i < end; ++i) {
        const float* box = boxes[i].data();
        if (view.shadow && items[i].shadowGroup == kNone) {
            continue;
        }
        if (view.reach) {
            const Aabb& r = *view.reach;
            if (box[0] > r.max.x || box[3] < r.min.x || box[1] > r.max.y || box[4] < r.min.y ||
                box[2] > r.max.z || box[5] < r.min.z) {
                continue;
            }
        }
        bool outside = box[0] > box[3];
        for (const Side& s : sides) {
            outside |=
                s.x * box[s.cornerX] + s.y * box[s.cornerY] + s.z * box[s.cornerZ] + s.distance <
                0.0f;
        }
        if (outside || (clipping != nullptr && items[i].clipRegion != 0 &&
                        outsideRegion(clipping->clipRegions[items[i].clipRegion - 1], boxes[i]))) {
            continue;
        }
        visible.push_back(static_cast<std::uint32_t>(i));
    }
}

void DrawList::group(const View& view, std::span<const std::vector<std::uint32_t>> visible,
                     std::vector<std::uint32_t>& batchOf) const {
    const Groups& groups = view.shadow ? m_shadowGroups : m_groups;
    std::vector<Batch3D>& batches = *view.batches;
    const Item* items = m_items.data();
    const auto groupOf = [&view](const Item& item) {
        return view.shadow ? item.shadowGroup : item.group;
    };
    // Count first, so that every list of instances is made in one go.
    batchOf.assign(groups.list.size(), kNone);
    std::vector<std::uint32_t> counts;
    for (const auto& block : visible) {
        for (const std::uint32_t i : block) {
            const std::uint32_t g = groupOf(items[i]);
            if (batchOf[g] == kNone) {
                const Group& from = groups.list[g];
                batchOf[g] = static_cast<std::uint32_t>(batches.size());
                Batch3D& batch = batches.emplace_back();
                batch.mesh = from.mesh;
                batch.surface = from.surface;
                batch.transparent = from.transparent;
                batch.clipRegion = from.clipRegion;
                batch.scatter = from.scatter;
                counts.push_back(0);
            }
            ++counts[batchOf[g]];
        }
    }
    for (std::size_t b = 0; b < batches.size(); ++b) {
        if (batches[b].scatter < 0) {
            batches[b].instances.reserve(counts[b]);
        }
    }
    for (const auto& block : visible) {
        for (const std::uint32_t i : block) {
            const Item& item = items[i];
            Batch3D& batch = batches[batchOf[groupOf(item)]];
            if (item.scatter < 0) {
                batch.instances.push_back(m_instances[i]);
            }
            if (item.palette >= 0) {
                batch.palettes.push_back(item.palette);
            }
        }
    }
}

void DrawList::takePalettes(std::span<const View> views, Frame3D& frame) {
    frame.palettes.clear();
    frame.morphs.clear();
    if (m_palettes.empty()) {
        return;
    }
    m_framePalettes.assign(m_palettes.size(), -1);
    for (const View& view : views) {
        for (Batch3D& batch : *view.batches) {
            for (int& palette : batch.palettes) {
                int& taken = m_framePalettes[static_cast<std::size_t>(palette)];
                if (taken < 0) {
                    taken = static_cast<int>(frame.palettes.size());
                    const auto p = static_cast<std::size_t>(palette);
                    frame.palettes.push_back(std::move(m_palettes[p]));
                    frame.morphs.push_back(std::move(m_morphs[p]));
                }
                palette = taken;
            }
        }
    }
}

void DrawList::sort(std::span<const View> views, Frame3D& frame, RenderStats3D& stats) {
    for (const View& view : views) {
        view.batches->clear();
    }
    const std::size_t draws = m_items.size();
    const std::size_t blocks = (draws + kCullBlock - 1) / kCullBlock;
    const bool threads = draws * views.size() >= kWorthThreads;
    const auto each = [threads](std::size_t count, const auto& body) {
        parallelFor(count, threads ? 1 : count, [&body](std::size_t begin, std::size_t end) {
            for (std::size_t i = begin; i < end; ++i) {
                body(i);
            }
        });
    };
    if (m_visible.size() < views.size() * blocks) {
        m_visible.resize(views.size() * blocks);
    }
    each(views.size() * blocks, [&](std::size_t i) {
        const std::size_t view = i / blocks;
        const std::size_t begin = i % blocks * kCullBlock;
        m_visible[i].clear();
        cull(views[view], view == 0 ? &frame : nullptr, begin, std::min(begin + kCullBlock, draws),
             m_visible[i]);
    });
    if (m_batchOf.size() < views.size()) {
        m_batchOf.resize(views.size());
    }
    each(views.size(), [&](std::size_t v) {
        group(views[v], std::span(m_visible).subspan(v * blocks, blocks), m_batchOf[v]);
    });
    takePalettes(views, frame);

    for (std::size_t v = 0; v < views.size(); ++v) {
        for (std::size_t b = 0; b < blocks; ++b) {
            const auto& visible = m_visible[v * blocks + b];
            if (views[v].shadow) {
                stats.shadowCasters += views[v].reach ? 0 : visible.size();
                continue;
            }
            stats.visible += visible.size();
            for (const std::uint32_t i : visible) {
                stats.triangles += m_items[i].triangles;
                if (m_items[i].scatter >= 0) {
                    stats.scattered +=
                        frame.scatters[static_cast<std::size_t>(m_items[i].scatter)].copies->size();
                }
            }
        }
    }
}

} // namespace splitter::detail
