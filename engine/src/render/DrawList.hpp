#pragma once
// Private: what a frame draws, and sorting that into batches for each view of it (the
// camera's, the sun's, and those of every light with shadows). Scenes have thousands of
// draws and up to 18 views, so this is one of the engine's hot loops: a draw finds its
// group (everything it could share a batch with) once, when it is added, and each view
// only culls boxes and counts. Views are worked on in parallel.

#include "splitter/render/Renderer3D.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace splitter::detail {

class DrawList {
public:
    struct Draw {
        std::uint32_t mesh = 0;
        Aabb bounds; ///< in the world
        std::size_t triangles = 0;
        Instance3D instance;
        bool castShadows = true;
        /// From addPalette(), or -1.
        int palette = -1;
        std::uint32_t clipRegion = 0;
        /// Index into Frame3D::scatters, or -1.
        int scatter = -1;
    };

    /// One picture of the scene to sort draws for.
    struct View {
        Frustum frustum;
        /// Leaves out what does not touch this box (a light's reach).
        std::optional<Aabb> reach;
        /// Only what casts shadows, in batches that ignore how it looks.
        bool shadow = false;
        std::vector<Batch3D>* batches = nullptr; ///< filled by sort()
    };

    void clear();
    void add(const Draw& draw, const Surface3D& surface);
    /// Joint matrices for a draw, and its morph target weights (empty for none).
    int addPalette(std::vector<Mat4> joints, std::vector<float> morphs);
    [[nodiscard]] std::size_t size() const { return m_items.size(); }

    /// Fills every view's batches, and `frame.palettes` and `frame.morphs` with what they
    /// use. Batches come in the order their first draw was added. The first view has to be
    /// the camera's: the frame's clip regions apply to it, and `stats` counts what it sees.
    void sort(std::span<const View> views, Frame3D& frame, RenderStats3D& stats);

private:
    static constexpr std::uint32_t kNone = 0xFFFFFFFFu;

    /// Draws that can share a batch.
    struct Group {
        std::uint64_t hash = 0;
        std::uint32_t mesh = 0;
        Surface3D surface;
        bool transparent = false;
        std::uint32_t clipRegion = 0;
        int morphPalette = -1; ///< morphed draws are alone, because of their weights
        int scatter = -1;
        std::uint32_t shadowGroup = kNone;

        [[nodiscard]] bool sameAs(const Group& other) const;
    };
    /// A hash table from groups to their index.
    struct Groups {
        std::vector<Group> list;
        std::vector<std::uint32_t> slots;

        void clear();
        std::uint32_t find(const Group& group);

    private:
        void grow();
    };
    /// The rest of a draw, small enough to go through all of them quickly.
    struct Item {
        std::uint32_t group = 0;
        std::uint32_t shadowGroup = kNone; ///< kNone casts no shadow
        std::uint32_t clipRegion = 0;
        int palette = -1;
        int scatter = -1;
        std::uint32_t triangles = 0;
    };
    using Box = std::array<float, 6>; ///< min, then max

    static std::uint64_t hashOf(const Group& group);
    void cull(const View& view, const Frame3D* clipping, std::size_t begin, std::size_t end,
              std::vector<std::uint32_t>& visible) const;
    void group(const View& view, std::span<const std::vector<std::uint32_t>> visible,
               std::vector<std::uint32_t>& batchOf) const;
    void takePalettes(std::span<const View> views, Frame3D& frame);

    // One entry per draw in each.
    std::vector<Box> m_boxes;
    std::vector<Item> m_items;
    std::vector<Instance3D> m_instances;

    Groups m_groups;
    Groups m_shadowGroups;
    std::vector<std::vector<Mat4>> m_palettes;
    std::vector<std::vector<float>> m_morphs;
    // Kept between frames for their memory.
    std::vector<std::vector<std::uint32_t>> m_visible;
    std::vector<std::vector<std::uint32_t>> m_batchOf;
    std::vector<int> m_framePalettes;
};

} // namespace splitter::detail
