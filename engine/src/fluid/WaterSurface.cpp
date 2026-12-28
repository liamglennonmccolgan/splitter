#include "splitter/fluid/WaterSurface.hpp"

#include "splitter/core/Parallel.hpp"
#include "splitter/fluid/FluidSystem.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

namespace splitter {

/// Three waves that cross at slight angles, as fast as waves of their length are.
float WaterBody::swell(float x, float z, float depth, float ahead) const {
    if (waveHeight <= 0.0f) {
        return 0.0f;
    }
    struct Wave {
        float share, length, angle;
    };
    constexpr Wave kWaves[] = {{0.55f, 1.0f, 0.0f}, {0.3f, 0.62f, 0.7f}, {0.15f, 0.37f, -0.9f}};
    float sum = 0.0f;
    for (const Wave& wave : kWaves) {
        const float number = 2.0f * kPi / (waveLength * wave.length);
        const float angle = waveAngle + (twoD ? 0.0f : wave.angle);
        const double turn = std::sqrt(9.81f * number) * (time + static_cast<double>(ahead));
        const float along = number * (x * std::cos(angle) + z * std::sin(angle));
        sum += wave.share *
               std::sin(along - static_cast<float>(std::fmod(turn, 2.0 * 3.14159265358979)));
    }
    // Smaller where it is shallow, down to nothing at the shore.
    return 0.5f * waveHeight * sum * std::min(depth / waveHeight, 1.0f);
}

namespace {

/// Rows per piece of a parallel loop.
constexpr std::size_t kRows = 8;

/// Calls `body(z)` for 0..rows, on several threads.
template <typename Body> void eachRow(int rows, const Body& body) {
    parallelFor(static_cast<std::size_t>(rows), kRows, [&](std::size_t begin, std::size_t end) {
        for (std::size_t z = begin; z < end; ++z) {
            body(static_cast<int>(z));
        }
    });
}

/// The height of the surface at every column that shows some: wet ones, and those
/// beside them, where it goes on into the shore or comes down to lower ground.
struct Heights {
    std::vector<float> height;
    std::vector<std::uint8_t> shown;
};

Heights surfaceHeights(const WaterBody& water, float ahead) {
    const WaterGrid& grid = water.grid;
    const int nx = grid.cellsX();
    const int nz = grid.cellsZ();
    const float cell = grid.cellSize();
    Heights out;
    out.height.resize(grid.cellCount(), 0.0f);
    out.shown.resize(grid.cellCount(), 0);
    eachRow(nz, [&](int z) {
        for (int x = 0; x < nx; ++x) {
            const std::size_t c = grid.index(x, z);
            if (grid.wet(c)) {
                out.height[c] = grid.surface(c) + water.swell((static_cast<float>(x) + 0.5f) * cell,
                                                              (static_cast<float>(z) + 0.5f) * cell,
                                                              grid.depth(c), ahead);
                out.shown[c] = 1;
            }
        }
    });
    if (water.twoD) {
        return out;
    }
    // Beside wet columns. Reads `wet`, because rows at once must not see each other's changes.
    const std::vector<std::uint8_t> wet = out.shown;
    eachRow(nz, [&](int z) {
        for (int x = 0; x < nx; ++x) {
            const std::size_t c = grid.index(x, z);
            if (wet[c] == 1) {
                continue;
            }
            float sum = 0.0f;
            int count = 0;
            for (int dz = std::max(z - 1, 0); dz <= std::min(z + 1, nz - 1); ++dz) {
                for (int dx = std::max(x - 1, 0); dx <= std::min(x + 1, nx - 1); ++dx) {
                    const std::size_t n = grid.index(dx, dz);
                    if (wet[n] == 1) {
                        sum += out.height[n];
                        ++count;
                    }
                }
            }
            if (count > 0) {
                out.height[c] =
                    std::min(sum / static_cast<float>(count), grid.ground(c) + 2.0f * cell);
                // Over lower ground it ends there instead of in the air.
                if (grid.ground(c) < out.height[c] - 0.5f * cell) {
                    out.height[c] = grid.ground(c) - 0.02f * cell;
                }
                out.shown[c] = 2;
            }
        }
    });
    return out;
}

} // namespace

Aabb waterSurfaceBounds(const WaterBody& water) {
    return waterSurfaceBounds(water, 0, 0, water.grid.cellsX(), water.grid.cellsZ());
}

bool waterSurfaceInView(const WaterBody& water, const Frustum& frustum) {
    // One box around a long river that crosses the corner of the view is nearly always partly
    // in it, and drawing any water costs phones another render pass.
    constexpr int kBlock = 8;
    const WaterGrid& grid = water.grid;
    if (!frustum.intersects(waterSurfaceBounds(water))) {
        return false;
    }
    for (int z = 0; z < grid.cellsZ(); z += kBlock) {
        for (int x = 0; x < grid.cellsX(); x += kBlock) {
            if (frustum.intersects(waterSurfaceBounds(water, x, z, x + kBlock, z + kBlock))) {
                return true;
            }
        }
    }
    return false;
}

Aabb waterSurfaceBounds(const WaterBody& water, int fromX, int fromZ, int toX, int toZ) {
    const WaterGrid& grid = water.grid;
    const int nx = grid.cellsX();
    const int nz = grid.cellsZ();
    int x0 = nx;
    int z0 = nz;
    int x1 = -1;
    int z1 = -1;
    float high = -INFINITY;
    for (int z = std::max(fromZ, 0); z < std::min(toZ, nz); ++z) {
        for (int x = std::max(fromX, 0); x < std::min(toX, nx); ++x) {
            const std::size_t c = grid.index(x, z);
            if (grid.wet(c)) {
                x0 = std::min(x0, x);
                x1 = std::max(x1, x);
                z0 = std::min(z0, z);
                z1 = std::max(z1, z);
                high = std::max(high, grid.surface(c));
            }
        }
    }
    Aabb box;
    if (x1 < 0) {
        return box; // dry
    }
    // The surface goes on into the columns beside wet ones, where it meets the shore.
    x0 = std::max(x0 - 1, 0);
    z0 = std::max(z0 - 1, 0);
    x1 = std::min(x1 + 1, nx - 1);
    z1 = std::min(z1 + 1, nz - 1);
    float low = INFINITY;
    for (int z = z0; z <= z1; ++z) {
        for (int x = x0; x <= x1; ++x) {
            low = std::min(low, grid.ground(grid.index(x, z)));
        }
    }
    // There it reaches a little below the ground.
    const float cell = grid.cellSize();
    low -= water.waveHeight + cell;
    high += water.waveHeight + cell;
    for (const int x : {x0, x1 + 1}) {
        for (const int z : {z0, z1 + 1}) {
            const Vec2 at{static_cast<float>(x) * cell, static_cast<float>(z) * cell};
            box.add(water.toWorld(at.x, at.y, low));
            box.add(water.toWorld(at.x, at.y, high));
        }
    }
    return box;
}

void buildWaterSurface(const WaterBody& water, float ahead, FluidMesh& mesh) {
    const WaterGrid& grid = water.grid;
    const int nx = grid.cellsX();
    const int nz = grid.cellsZ();
    const float cell = grid.cellSize();
    const Heights heights = surfaceHeights(water, ahead);
    const auto shown = [&](int x, int z) {
        return x >= 0 && z >= 0 && x < nx && z < nz && heights.shown[grid.index(x, z)] != 0;
    };

    // A vertex at every corner of a shown column. Count them first, and the columns, so
    // that rows can be filled in at once.
    constexpr std::uint32_t kNone = ~0u;
    std::vector<std::uint32_t> corner(
        static_cast<std::size_t>(nx + 1) * static_cast<std::size_t>(nz + 1), kNone);
    const auto cornerIndex = [&](int x, int z) {
        return static_cast<std::size_t>(z) * static_cast<std::size_t>(nx + 1) +
               static_cast<std::size_t>(x);
    };
    std::vector<std::uint32_t> firstColumn(static_cast<std::size_t>(nz) + 1, 0);
    std::uint32_t corners = 0;
    for (int z = 0; z <= nz; ++z) {
        std::uint32_t columns = 0;
        for (int x = 0; x <= nx; ++x) {
            const bool here = shown(x, z);
            columns += here ? 1 : 0;
            if (here || shown(x - 1, z) || shown(x, z - 1) || shown(x - 1, z - 1)) {
                corner[cornerIndex(x, z)] = corners++;
            }
        }
        if (z < nz) {
            firstColumn[static_cast<std::size_t>(z) + 1] =
                firstColumn[static_cast<std::size_t>(z)] + columns;
        }
    }
    mesh.positions.resize(corners);
    mesh.normals.resize(corners);
    mesh.flows.resize(corners);
    mesh.indices.resize(static_cast<std::size_t>(firstColumn.back()) * 6);

    // Each at the average height around it.
    eachRow(nz + 1, [&](int z) {
        for (int x = 0; x <= nx; ++x) {
            const std::uint32_t at = corner[cornerIndex(x, z)];
            if (at == kNone) {
                continue;
            }
            float sum = 0.0f;
            float flowX = 0.0f;
            float flowZ = 0.0f;
            int count = 0;
            for (int dz = z - 1; dz <= z; ++dz) {
                for (int dx = x - 1; dx <= x; ++dx) {
                    if (shown(dx, dz)) {
                        const std::size_t c = grid.index(dx, dz);
                        sum += heights.height[c];
                        flowX += grid.flowX(c);
                        flowZ += grid.flowZ(c);
                        ++count;
                    }
                }
            }
            const float share = 1.0f / static_cast<float>(count);
            mesh.positions[at] = water.toWorld(static_cast<float>(x) * cell,
                                               static_cast<float>(z) * cell, sum * share);
            mesh.flows[at] = (water.axisX * flowX + water.axisZ * flowZ) * share;
        }
    });
    eachRow(nz + 1, [&](int z) {
        for (int x = 0; x <= nx; ++x) {
            const std::uint32_t at = corner[cornerIndex(x, z)];
            if (at == kNone) {
                continue;
            }
            const auto slope = [&](int dx, int dz) {
                float low = mesh.positions[at].y;
                float high = low;
                float cells = 0.0f;
                if (x - dx >= 0 && z - dz >= 0) {
                    if (const auto i = corner[cornerIndex(x - dx, z - dz)]; i != kNone) {
                        low = mesh.positions[i].y;
                        cells += 1.0f;
                    }
                }
                if (x + dx <= nx && z + dz <= nz) {
                    if (const auto i = corner[cornerIndex(x + dx, z + dz)]; i != kNone) {
                        high = mesh.positions[i].y;
                        cells += 1.0f;
                    }
                }
                return cells > 0.0f ? (high - low) / (cells * cell) : 0.0f;
            };
            mesh.normals[at] =
                normalize(kUp - water.axisX * slope(1, 0) - water.axisZ * slope(0, 1));
        }
    });
    // axisZ x axisX is up, so these wind counter-clockwise from above.
    eachRow(nz, [&](int z) {
        std::size_t at = static_cast<std::size_t>(firstColumn[static_cast<std::size_t>(z)]) * 6;
        for (int x = 0; x < nx; ++x) {
            if (!shown(x, z)) {
                continue;
            }
            const std::uint32_t a = corner[cornerIndex(x, z)];
            const std::uint32_t b = corner[cornerIndex(x, z + 1)];
            const std::uint32_t c = corner[cornerIndex(x + 1, z + 1)];
            const std::uint32_t d = corner[cornerIndex(x + 1, z)];
            for (const std::uint32_t i : {a, b, c, a, c, d}) {
                mesh.indices[at++] = i;
            }
        }
    });
}

void buildWaterSection(const WaterBody& water, float ahead, FluidMesh& mesh) {
    mesh.clear();
    const WaterGrid& grid = water.grid;
    const int nx = grid.cellsX();
    const float cell = grid.cellSize();
    const Heights heights = surfaceHeights(water, ahead);
    const float rim = 0.35f * cell;
    for (int x = 0; x < nx; ++x) {
        const std::size_t c = grid.index(x, 0);
        if (heights.shown[c] == 0) {
            continue;
        }
        const float bottom = grid.ground(c);
        const Vec3 flow = water.axisX * grid.flowX(c);
        const auto first = static_cast<std::uint32_t>(mesh.positions.size());
        for (int side = 0; side < 2; ++side) {
            // The surface joins that of the next column, if it has water too.
            const int next = x + (side == 0 ? -1 : 1);
            float top = heights.height[c];
            if (next >= 0 && next < nx) {
                const std::size_t n = grid.index(next, 0);
                if (heights.shown[n] != 0) {
                    top = 0.5f * (top + heights.height[n]);
                }
            }
            top = std::max(top, bottom);
            const float at = static_cast<float>(x + side) * cell;
            for (const auto& [height, inside] :
                 {std::pair{top, 0.0f}, std::pair{std::max(top - rim, bottom), 1.0f},
                  std::pair{bottom, 1.0f}}) {
                Vec3 p = water.toWorld(at, 0.0f, height);
                p.z = water.corner.z;
                mesh.positions.push_back(p);
                mesh.normals.push_back({0.0f, 0.0f, inside});
                mesh.flows.push_back(flow);
            }
        }
        for (const std::uint32_t row : {0u, 1u}) {
            const std::uint32_t a = first + row;
            mesh.indices.insert(mesh.indices.end(), {a, a + 1, a + 4, a, a + 4, a + 3});
        }
    }
}

} // namespace splitter
