#include "splitter/fluid/FluidSurface.hpp"

#include "splitter/core/Parallel.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <numeric>

namespace splitter {

namespace {

/// The skin is found block by block, each this many cells wide, and only where
/// there are particles.
constexpr int kBlock = 8;
/// A block looks one cell beyond its low sides, so that it can make every
/// triangle that starts in it without asking its neighbors.
constexpr int kNodes = kBlock + 2;
/// A bit for each node of a row.
constexpr std::uint32_t kAllNodes = (1u << kNodes) - 1;
/// Less than this weighs nothing.
constexpr float kTrace = 1e-6f;

struct Settings {
    std::span<const Vec3> positions;
    std::span<const Vec3> velocities;
    float cell = 0.1f;
    /// Distance from a particle to the skin, and to where it stops mattering.
    float radius = 0.1f;
    float reach = 0.2f;
    bool twoD = false;
};

/// Weighted sums over the particles near a grid point: the weights themselves, the way
/// from the particles (3), their velocities (3), and one that is always 0. A plain array
/// of eight, so that the compiler adds to all of them at once.
constexpr std::size_t kSums = 8;
struct Sums {
    float of[kSums];
};

/// The liquid around one grid point.
struct Node {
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

/// Puts touches in order of block, and of particle within a block.
void sortByBlock(std::vector<Touch>& touches) {
    constexpr int kMost = 1 << 21;
    std::array<int, 3> low{kMost, kMost, kMost};
    std::array<int, 3> high{-kMost, -kMost, -kMost};
    for (const Touch& t : touches) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const int at = part(t.block, static_cast<int>(axis) * 21);
            low[axis] = std::min(low[axis], at);
            high[axis] = std::max(high[axis], at);
        }
    }
    std::array<std::size_t, 3> wide{};
    double all = 1.0;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        wide[axis] = static_cast<std::size_t>(std::max(high[axis] - low[axis] + 1, 1));
        all *= static_cast<double>(wide[axis]);
    }
    if (all > 65536.0 + 4.0 * static_cast<double>(touches.size())) {
        // Spread too thin to count block by block.
        std::ranges::sort(touches, [](const Touch& a, const Touch& b) {
            return a.block != b.block ? a.block < b.block : a.particle < b.particle;
        });
        return;
    }
    const auto place = [&](std::uint64_t key) {
        return (static_cast<std::size_t>(part(key, 42) - low[2]) * wide[1] +
                static_cast<std::size_t>(part(key, 21) - low[1])) *
                   wide[0] +
               static_cast<std::size_t>(part(key, 0) - low[0]);
    };
    std::vector<std::uint32_t> next(wide[0] * wide[1] * wide[2] + 1, 0);
    for (const Touch& t : touches) {
        ++next[place(t.block) + 1];
    }
    std::partial_sum(next.begin(), next.end(), next.begin());
    std::vector<Touch> sorted(touches.size());
    for (const Touch& t : touches) {
        sorted[next[place(t.block)]++] = t;
    }
    touches.swap(sorted);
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
    sortByBlock(touches);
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
          m_sums(static_cast<std::size_t>(kNodes * kNodes * m_layers)), m_nodes(m_sums.size()),
          m_inside(static_cast<std::size_t>(kNodes * m_layers)) {}

    void build(const Block& block, FluidMesh& mesh) {
        m_origin = {static_cast<float>(block.x * kBlock - 1) * m_settings.cell,
                    static_cast<float>(block.y * kBlock - 1) * m_settings.cell,
                    m_settings.twoD ? 0.0f
                                    : static_cast<float>(block.z * kBlock - 1) * m_settings.cell};
        if (!measure(block)) {
            return;
        }
        if (m_settings.twoD) {
            for (int y = 0; y < kNodes; ++y) {
                finish(y, 0, kAllNodes);
            }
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
        const float cell = m_settings.cell;
        const float reach = m_settings.reach;
        const float inverse = 1.0f / (reach * reach);
        const auto range = [&](float v) {
            const float low = std::max((v - reach) / cell, 0.0f);
            const float high = std::max((v + reach) / cell, -1.0f);
            const int first = static_cast<int>(low);
            return std::pair{static_cast<float>(first) < low ? first + 1 : first,
                             std::min(static_cast<int>(high + 1.0f) - 1, kNodes - 1)};
        };
        std::ranges::fill(m_sums, Sums{});
        for (std::uint32_t t = block.first; t < block.last; ++t) {
            const std::uint32_t i = m_touches[t].particle;
            const Vec3 local = m_settings.positions[i] - m_origin;
            const Vec3 flow = m_settings.velocities[i];
            const auto [x0, x1] = range(local.x);
            const auto [y0, y1] = range(local.y);
            const auto [z0, z1] = m_settings.twoD ? std::pair{0, 0} : range(local.z);
            for (int z = z0; z <= z1; ++z) {
                const float dz = static_cast<float>(z) * cell - local.z;
                for (int y = y0; y <= y1; ++y) {
                    const float dy = static_cast<float>(y) * cell - local.y;
                    const float across = 1.0f - (dy * dy + dz * dz) * inverse;
                    if (across <= 0.0f) {
                        continue;
                    }
                    // A plain pointer: Debug builds on Windows check every access to a vector.
                    Sums* const row = m_sums.data() + at(0, y, z);
                    for (int x = x0; x <= x1; ++x) {
                        const float dx = static_cast<float>(x) * cell - local.x;
                        const float k = across - dx * dx * inverse;
                        if (k <= 0.0f) {
                            continue;
                        }
                        const float w = k * k * k;
                        const float each[kSums] = {1.0f, dx, dy, dz, flow.x, flow.y, flow.z, 0.0f};
                        float* const sums = row[x].of;
                        for (std::size_t n = 0; n < kSums; ++n) {
                            sums[n] += each[n] * w;
                        }
                    }
                }
            }
        }
        // Most nodes are far from the skin, so for now only find on which side they are.
        std::uint32_t any = 0;
        std::uint32_t all = kAllNodes;
        const Sums* sums = m_sums.data();
        for (std::uint32_t& row : m_inside) {
            row = 0;
            for (std::uint32_t x = 0; x < kNodes; ++x, ++sums) {
                const float* const of = sums->of;
                const float skin = of[0] * radiusAt(of[0]);
                const float way = of[1] * of[1] + of[2] * of[2] + of[3] * of[3];
                row |= of[0] > kTrace && way < skin * skin ? 1u << x : 0u;
            }
            any |= row;
            all &= row;
        }
        return any != 0 && (all != kAllNodes || m_settings.twoD);
    }

    /// How far the skin is from particles that weigh this much: less around lone drops,
    /// more where many particles side by side would otherwise leave a gap to the wall
    /// they lie against.
    [[nodiscard]] float radiusAt(float weight) const {
        return m_settings.radius * (1.0f + 0.35f * std::clamp((weight - 0.7f) / 0.6f, 0.0f, 1.0f));
    }

    /// Works out the nodes of a row whose bits are set.
    void finish(int y, int z, std::uint32_t row) {
        for (; row != 0; row &= row - 1) {
            const std::size_t n = at(std::countr_zero(row), y, z);
            const float* const of = m_sums.data()[n].of;
            Node& node = m_nodes.data()[n];
            node.weight = of[0];
            if (node.weight > kTrace) {
                node.distance =
                    length(Vec3{of[1], of[2], of[3]}) / node.weight - radiusAt(node.weight);
                node.flow = Vec3{of[4], of[5], of[6]} / node.weight;
            } else {
                node.distance = m_settings.reach - m_settings.radius;
                node.flow = {};
            }
        }
    }

    /// Which nodes of a row are inside the liquid, a bit for each.
    [[nodiscard]] std::uint32_t insideRow(int y, int z) const {
        return m_inside.data()[z * kNodes + y];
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
        // The skin crosses the cells whose corners are not all on the same side.
        const auto crossed = [&](int y, int z) {
            const std::uint32_t a = insideRow(y, z);
            const std::uint32_t b = insideRow(y + 1, z);
            const std::uint32_t c = insideRow(y, z + 1);
            const std::uint32_t d = insideRow(y + 1, z + 1);
            const std::uint32_t any = a | b | c | d;
            const std::uint32_t all = a & b & c & d;
            return (any | any >> 1) & ~(all & all >> 1) & (kAllNodes >> 1);
        };
        m_needed.assign(m_inside.size(), 0);
        for (int z = 0; z < kNodes - 1; ++z) {
            for (int y = 0; y < kNodes - 1; ++y) {
                const std::uint32_t cells = crossed(y, z);
                for (const int row : {0, 1, kNodes, kNodes + 1}) {
                    m_needed[static_cast<std::size_t>(z * kNodes + y + row)] |= cells | cells << 1;
                }
            }
        }
        for (int z = 0; z < kNodes; ++z) {
            for (int y = 0; y < kNodes; ++y) {
                finish(y, z, m_needed[static_cast<std::size_t>(z * kNodes + y)]);
            }
        }
        for (int z = 0; z < kNodes - 1; ++z) {
            for (int y = 0; y < kNodes - 1; ++y) {
                for (std::uint32_t cells = crossed(y, z); cells != 0; cells &= cells - 1) {
                    const int x = std::countr_zero(cells);
                    std::array<const Node*, 8> corners{};
                    for (int c = 0; c < 8; ++c) {
                        corners[static_cast<std::size_t>(c)] =
                            &m_nodes[at(x + (c & 1), y + ((c >> 1) & 1), z + (c >> 2))];
                    }
                    m_vertex[at(x, y, z)] = static_cast<std::uint32_t>(mesh.positions.size());
                    addVertex(corners, pointOf(x, y, z), mesh);
                }
            }
        }
        // Each grid line that starts in this block and crosses the skin gets a
        // square between the four cells around it.
        constexpr std::uint32_t kStarts = (kAllNodes >> 1) & ~1u;
        for (int z = 1; z < kNodes - 1; ++z) {
            for (int y = 1; y < kNodes - 1; ++y) {
                const std::uint32_t here = insideRow(y, z);
                const std::uint32_t alongX = here ^ here >> 1;
                const std::uint32_t alongY = here ^ insideRow(y + 1, z);
                const std::uint32_t alongZ = here ^ insideRow(y, z + 1);
                for (std::uint32_t lines = (alongX | alongY | alongZ) & kStarts; lines != 0;
                     lines &= lines - 1) {
                    const int x = std::countr_zero(lines);
                    const std::uint32_t bit = 1u << x;
                    const bool in = (here & bit) != 0;
                    if ((alongX & bit) != 0) {
                        square(in, at(x, y - 1, z - 1), at(x, y, z - 1), at(x, y, z),
                               at(x, y - 1, z), mesh);
                    }
                    if ((alongY & bit) != 0) {
                        square(in, at(x - 1, y, z - 1), at(x - 1, y, z), at(x, y, z),
                               at(x, y, z - 1), mesh);
                    }
                    if ((alongZ & bit) != 0) {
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
    std::vector<Sums> m_sums;
    std::vector<Node> m_nodes;
    /// A bit for each node, row by row: whether it is inside the liquid, and whether the
    /// skin is next to it.
    std::vector<std::uint32_t> m_inside;
    std::vector<std::uint32_t> m_needed;
    std::vector<std::uint32_t> m_vertex;
    Vec3 m_origin;
};

} // namespace

void buildFluidSurface(std::span<const Vec3> positions, std::span<const Vec3> velocities,
                       float spacing, float detail, bool twoD, FluidMesh& mesh) {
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
    // Join the pieces up.
    std::vector<std::size_t> firstVertex(pieces.size() + 1, 0);
    std::vector<std::size_t> firstIndex(pieces.size() + 1, 0);
    for (std::size_t p = 0; p < pieces.size(); ++p) {
        firstVertex[p + 1] = firstVertex[p] + pieces[p].positions.size();
        firstIndex[p + 1] = firstIndex[p] + pieces[p].indices.size();
    }
    mesh.positions.resize(firstVertex.back());
    mesh.normals.resize(firstVertex.back());
    mesh.flows.resize(firstVertex.back());
    mesh.indices.resize(firstIndex.back());
    parallelFor(pieces.size(), 8, [&](std::size_t begin, std::size_t end) {
        for (std::size_t p = begin; p < end; ++p) {
            const FluidMesh& piece = pieces[p];
            const auto to = static_cast<std::ptrdiff_t>(firstVertex[p]);
            std::ranges::copy(piece.positions, mesh.positions.begin() + to);
            std::ranges::copy(piece.normals, mesh.normals.begin() + to);
            std::ranges::copy(piece.flows, mesh.flows.begin() + to);
            std::ranges::transform(
                piece.indices, mesh.indices.begin() + static_cast<std::ptrdiff_t>(firstIndex[p]),
                [first = static_cast<std::uint32_t>(firstVertex[p])](std::uint32_t i) {
                    return first + i;
                });
        }
    });
}

} // namespace splitter
