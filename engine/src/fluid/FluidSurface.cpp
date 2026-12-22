#include "splitter/fluid/FluidSurface.hpp"

#include "splitter/core/Parallel.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace splitter {

namespace {

/// The skin is found block by block, each this many cells wide, and only where
/// there are particles.
constexpr int kBlock = 8;
/// A block looks one cell beyond its low sides, so that it can make every
/// triangle that starts in it without asking its neighbors.
constexpr int kNodes = kBlock + 2;

struct Settings {
    std::span<const Vec3> positions;
    std::span<const Vec3> velocities;
    float cell = 0.1f;
    /// Distance from a particle to the skin, and to where it stops mattering.
    float radius = 0.1f;
    float reach = 0.2f;
    bool twoD = false;
};

/// The liquid around one grid point.
struct Node {
    Vec3 center; ///< weighted sum of particle positions, then the point itself
    Vec3 flow;
    float weight = 0.0f;
    /// Distance to the skin: negative inside.
    float distance = 0.0f;
};

struct Block {
    int x = 0;
    int y = 0;
    int z = 0;
    std::uint32_t first = 0;
    std::uint32_t last = 0;
};

struct Touch {
    std::uint64_t block;
    std::uint32_t particle;
};

constexpr std::int64_t kOffset = 1 << 20;

std::uint64_t blockKey(int x, int y, int z) {
    return (static_cast<std::uint64_t>(z + kOffset) << 42) |
           (static_cast<std::uint64_t>(y + kOffset) << 21) |
           static_cast<std::uint64_t>(x + kOffset);
}

int part(std::uint64_t key, int shift) {
    return static_cast<int>(static_cast<std::int64_t>((key >> shift) & 0x1FFFFF) - kOffset);
}

/// Finds which particles matter to which blocks.
void findBlocks(const Settings& s, std::vector<Touch>& touches, std::vector<Block>& blocks) {
    const float size = s.cell * kBlock;
    const auto low = [&](float v) { return static_cast<int>(std::floor((v - s.reach) / size)); };
    const auto high = [&](float v) {
        // Blocks also look at the cells just below them.
        return static_cast<int>(std::floor((v + s.reach + s.cell) / size));
    };
    touches.clear();
    for (std::uint32_t i = 0; i < s.positions.size(); ++i) {
        const Vec3 p = s.positions[i];
        if (!(std::abs(p.x) + std::abs(p.y) + std::abs(p.z) < size * 1e6f)) {
            continue;
        }
        for (int z = s.twoD ? 0 : low(p.z); z <= (s.twoD ? 0 : high(p.z)); ++z) {
            for (int y = low(p.y); y <= high(p.y); ++y) {
                for (int x = low(p.x); x <= high(p.x); ++x) {
                    touches.push_back({blockKey(x, y, z), i});
                }
            }
        }
    }
    std::ranges::sort(touches, [](const Touch& a, const Touch& b) {
        return a.block != b.block ? a.block < b.block : a.particle < b.particle;
    });
    blocks.clear();
    for (std::uint32_t i = 0; i < touches.size(); ++i) {
        const std::uint64_t key = touches[i].block;
        if (i == 0 || touches[i - 1].block != key) {
            blocks.push_back({part(key, 0), part(key, 21), part(key, 42), i, i});
        }
        blocks.back().last = i + 1;
    }
}

class BlockMesher {
public:
    BlockMesher(const Settings& settings, std::span<const Touch> touches)
        : m_settings(settings), m_touches(touches), m_layers(settings.twoD ? 1 : kNodes),
          m_nodes(static_cast<std::size_t>(kNodes * kNodes * m_layers)) {}

    void build(const Block& block, FluidMesh& mesh) {
        m_origin = {static_cast<float>(block.x * kBlock - 1) * m_settings.cell,
                    static_cast<float>(block.y * kBlock - 1) * m_settings.cell,
                    m_settings.twoD ? 0.0f
                                    : static_cast<float>(block.z * kBlock - 1) * m_settings.cell};
        if (!measure(block)) {
            return;
        }
        if (m_settings.twoD) {
            fill(mesh);
        } else {
            wrap(mesh);
        }
    }

private:
    [[nodiscard]] std::size_t at(int x, int y, int z) const {
        return static_cast<std::size_t>((z * kNodes + y) * kNodes + x);
    }

    /// Works out every node of a block. False if the skin does not pass through it
    /// (in 2D, if there is no liquid in it).
    bool measure(const Block& block) {
        std::ranges::fill(m_nodes, Node{});
        const float cell = m_settings.cell;
        const float reach = m_settings.reach;
        const auto range = [&](float v, int count) {
            return std::pair{std::max(static_cast<int>(std::ceil((v - reach) / cell)), 0),
                             std::min(static_cast<int>(std::floor((v + reach) / cell)), count - 1)};
        };
        // A plain pointer: Debug builds on Windows check every access to a vector.
        Node* const nodes = m_nodes.data();
        for (std::uint32_t t = block.first; t < block.last; ++t) {
            const std::uint32_t i = m_touches[t].particle;
            const Vec3 p = m_settings.positions[i];
            const Vec3 local = p - m_origin;
            const auto [x0, x1] = range(local.x, kNodes);
            const auto [y0, y1] = range(local.y, kNodes);
            const auto [z0, z1] = m_settings.twoD ? std::pair{0, 0} : range(local.z, kNodes);
            for (int z = z0; z <= z1; ++z) {
                for (int y = y0; y <= y1; ++y) {
                    for (int x = x0; x <= x1; ++x) {
                        const Vec3 to = Vec3{static_cast<float>(x), static_cast<float>(y),
                                             static_cast<float>(z)} *
                                            cell -
                                        local;
                        const float k = 1.0f - lengthSquared(to) / (reach * reach);
                        if (k > 0.0f) {
                            Node& node = nodes[at(x, y, z)];
                            const float w = k * k * k;
                            node.weight += w;
                            node.center += to * w;
                            node.flow += m_settings.velocities[i] * w;
                        }
                    }
                }
            }
        }
        bool inside = false;
        bool outside = false;
        for (Node& node : m_nodes) {
            if (node.weight > 1e-6f) {
                // Thinner around lone drops, thicker where many particles side by side
                // would otherwise leave a gap to the wall they lie against.
                const float many = std::clamp((node.weight - 0.7f) / 0.6f, 0.0f, 1.0f);
                node.distance =
                    length(node.center) / node.weight - m_settings.radius * (1.0f + 0.35f * many);
                node.flow = node.flow / node.weight;
            } else {
                node.distance = m_settings.reach - m_settings.radius;
            }
            (node.distance < 0.0f ? inside : outside) = true;
        }
        return inside && (outside || m_settings.twoD);
    }

    [[nodiscard]] Vec3 pointOf(int x, int y, int z) const {
        return m_origin +
               Vec3{static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)} *
                   m_settings.cell;
    }

    /// 3D: one vertex in each cell that the skin crosses, joined up across the
    /// grid lines it crosses (surface nets).
    void wrap(FluidMesh& mesh) {
        constexpr std::uint32_t kNone = ~0u;
        m_vertex.assign(m_nodes.size(), kNone);
        for (int z = 0; z < kNodes - 1; ++z) {
            for (int y = 0; y < kNodes - 1; ++y) {
                for (int x = 0; x < kNodes - 1; ++x) {
                    std::array<const Node*, 8> corners{};
                    int inside = 0;
                    for (int c = 0; c < 8; ++c) {
                        corners[static_cast<std::size_t>(c)] =
                            &m_nodes[at(x + (c & 1), y + ((c >> 1) & 1), z + (c >> 2))];
                        inside += corners[static_cast<std::size_t>(c)]->distance < 0.0f ? 1 : 0;
                    }
                    if (inside == 0 || inside == 8) {
                        continue;
                    }
                    m_vertex[at(x, y, z)] = static_cast<std::uint32_t>(mesh.positions.size());
                    addVertex(corners, pointOf(x, y, z), mesh);
                }
            }
        }
        // Each grid line that starts in this block and crosses the skin gets a
        // square between the four cells around it.
        for (int z = 1; z < kNodes - 1; ++z) {
            for (int y = 1; y < kNodes - 1; ++y) {
                for (int x = 1; x < kNodes - 1; ++x) {
                    const bool in = m_nodes[at(x, y, z)].distance < 0.0f;
                    if (in != (m_nodes[at(x + 1, y, z)].distance < 0.0f)) {
                        square(in, at(x, y - 1, z - 1), at(x, y, z - 1), at(x, y, z),
                               at(x, y - 1, z), mesh);
                    }
                    if (in != (m_nodes[at(x, y + 1, z)].distance < 0.0f)) {
                        square(in, at(x - 1, y, z - 1), at(x - 1, y, z), at(x, y, z),
                               at(x, y, z - 1), mesh);
                    }
                    if (in != (m_nodes[at(x, y, z + 1)].distance < 0.0f)) {
                        square(in, at(x - 1, y - 1, z), at(x, y - 1, z), at(x, y, z),
                               at(x - 1, y, z), mesh);
                    }
                }
            }
        }
    }

    void addVertex(const std::array<const Node*, 8>& corners, Vec3 low, FluidMesh& mesh) const {
        Vec3 sum;
        float crossings = 0.0f;
        for (int a = 0; a < 8; ++a) {
            for (int axis = 0; axis < 3; ++axis) {
                const int b = a | (1 << axis);
                const float da = corners[static_cast<std::size_t>(a)]->distance;
                const float db = corners[static_cast<std::size_t>(b)]->distance;
                if (a == b || (da < 0.0f) == (db < 0.0f)) {
                    continue;
                }
                const float t = da / (da - db);
                Vec3 p{static_cast<float>(a & 1), static_cast<float>((a >> 1) & 1),
                       static_cast<float>(a >> 2)};
                (axis == 0 ? p.x : axis == 1 ? p.y : p.z) += t;
                sum += p;
                crossings += 1.0f;
            }
        }
        const Vec3 p = sum / crossings;
        // The way out is the way the distance grows, here at the vertex.
        Vec3 normal;
        Vec3 flow;
        float weight = 0.0f;
        for (int c = 0; c < 8; ++c) {
            const Node& node = *corners[static_cast<std::size_t>(c)];
            const float x = (c & 1) != 0 ? p.x : 1.0f - p.x;
            const float y = (c & 2) != 0 ? p.y : 1.0f - p.y;
            const float z = (c & 4) != 0 ? p.z : 1.0f - p.z;
            normal += Vec3{(c & 1) != 0 ? y * z : -y * z, (c & 2) != 0 ? x * z : -x * z,
                           (c & 4) != 0 ? x * y : -x * y} *
                      node.distance;
            flow += node.flow * node.weight;
            weight += node.weight;
        }
        mesh.positions.push_back(low + p * m_settings.cell);
        mesh.normals.push_back(normalize(normal));
        mesh.flows.push_back(weight > 0.0f ? flow / weight : Vec3{});
    }

    void square(bool in, std::size_t a, std::size_t b, std::size_t c, std::size_t d,
                FluidMesh& mesh) const {
        const std::uint32_t va = m_vertex[a];
        const std::uint32_t vb = m_vertex[b];
        const std::uint32_t vc = m_vertex[c];
        const std::uint32_t vd = m_vertex[d];
        if (in) {
            mesh.indices.insert(mesh.indices.end(), {va, vb, vc, va, vc, vd});
        } else {
            mesh.indices.insert(mesh.indices.end(), {va, vc, vb, va, vd, vc});
        }
    }

    /// 2D: fills the part of each cell that is inside.
    void fill(FluidMesh& mesh) {
        constexpr std::array<std::array<int, 2>, 4> kCorners{{{0, 0}, {1, 0}, {1, 1}, {0, 1}}};
        for (int y = 1; y < kNodes - 1; ++y) {
            for (int x = 1; x < kNodes - 1; ++x) {
                const auto first = static_cast<std::uint32_t>(mesh.positions.size());
                std::uint32_t count = 0;
                for (std::size_t c = 0; c < 4; ++c) {
                    const auto [ax, ay] = kCorners[c];
                    const auto [bx, by] = kCorners[(c + 1) % 4];
                    const Node& a = m_nodes[at(x + ax, y + ay, 0)];
                    const Node& b = m_nodes[at(x + bx, y + by, 0)];
                    const Vec3 pa = pointOf(x + ax, y + ay, 0);
                    if (a.distance < 0.0f) {
                        const float deep = std::min(-a.distance / m_settings.radius, 1.0f);
                        mesh.positions.push_back(pa);
                        mesh.normals.push_back({0.0f, 0.0f, deep});
                        mesh.flows.push_back(a.flow);
                        ++count;
                    }
                    if ((a.distance < 0.0f) != (b.distance < 0.0f)) {
                        const float t = a.distance / (a.distance - b.distance);
                        mesh.positions.push_back(pa + (pointOf(x + bx, y + by, 0) - pa) * t);
                        mesh.normals.push_back({});
                        mesh.flows.push_back(a.distance < 0.0f ? a.flow : b.flow);
                        ++count;
                    }
                }
                for (std::uint32_t i = 2; i < count; ++i) {
                    mesh.indices.insert(mesh.indices.end(), {first, first + i - 1, first + i});
                }
            }
        }
    }

    const Settings& m_settings;
    std::span<const Touch> m_touches;
    int m_layers;
    std::vector<Node> m_nodes;
    std::vector<std::uint32_t> m_vertex;
    Vec3 m_origin;
};

} // namespace

void buildFluidSurface(std::span<const Vec3> positions, std::span<const Vec3> velocities,
                       float spacing, float detail, bool twoD, FluidMesh& mesh) {
    mesh.clear();
    Settings settings;
    settings.positions = positions;
    settings.velocities = velocities;
    settings.cell = spacing / std::clamp(detail, 0.25f, 8.0f);
    settings.radius = 0.75f * spacing;
    settings.reach = 1.6f * spacing;
    settings.twoD = twoD;
    std::vector<Touch> touches;
    std::vector<Block> blocks;
    findBlocks(settings, touches, blocks);

    constexpr std::size_t kGrain = 8;
    std::vector<FluidMesh> pieces((blocks.size() + kGrain - 1) / kGrain);
    parallelFor(pieces.size(), 1, [&](std::size_t begin, std::size_t end) {
        BlockMesher mesher(settings, touches);
        for (std::size_t p = begin; p < end; ++p) {
            for (std::size_t b = p * kGrain; b < std::min((p + 1) * kGrain, blocks.size()); ++b) {
                mesher.build(blocks[b], pieces[p]);
            }
        }
    });
    for (const FluidMesh& piece : pieces) {
        const auto first = static_cast<std::uint32_t>(mesh.positions.size());
        mesh.positions.insert(mesh.positions.end(), piece.positions.begin(), piece.positions.end());
        mesh.normals.insert(mesh.normals.end(), piece.normals.begin(), piece.normals.end());
        mesh.flows.insert(mesh.flows.end(), piece.flows.begin(), piece.flows.end());
        mesh.indices.reserve(mesh.indices.size() + piece.indices.size());
        for (const std::uint32_t i : piece.indices) {
            mesh.indices.push_back(first + i);
        }
    }
}

} // namespace splitter
