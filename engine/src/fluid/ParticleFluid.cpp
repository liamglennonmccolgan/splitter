#include "splitter/fluid/ParticleFluid.hpp"

#include "splitter/core/Parallel.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace splitter {

namespace {

/// Most neighbors one particle takes into account. Liquid at rest has about 30.
constexpr std::size_t kMaxNeighbors = 64;
/// Particles per piece of a parallel loop.
constexpr std::size_t kGrain = 256;
/// Keeps distances above zero, in square meters.
constexpr float kTiny = 1e-12f;
/// Fastest a particle may move in one substep, in ranges.
constexpr float kMaxStep = 4.0f;

/// Share of each correction to make, since neighbors make theirs at the same time.
constexpr float kEase = 0.5f;
/// Share of a step's pressure that the next one starts from.
constexpr float kRemembered = 0.5f;

/// How much of the friction that comes with pressure to undo (see freeSwirls).
/// Above 1 because it also makes up for motion that is lost elsewhere.
constexpr float kFreed = 1.7f;
/// Thicker liquid than this keeps that friction.
constexpr float kThick = 0.5f;
/// Slower liquid keeps it as well, so that it comes to rest: a share of the
/// speed of a wave as deep as the distance between particles.
constexpr float kCalm = 0.2f;

/// One particle's neighbors, side by side so that the compiler can work on
/// several at a time.
struct Around {
    std::array<float, kMaxNeighbors> x;
    std::array<float, kMaxNeighbors> y;
    std::array<float, kMaxNeighbors> z;
    std::array<float, kMaxNeighbors> value;
};

/// Cell coordinates packed into one number.
std::uint64_t cellKey(std::int64_t x, std::int64_t y, std::int64_t z) {
    constexpr std::int64_t kOffset = 1 << 20;
    constexpr std::uint64_t kMask = (1u << 21) - 1;
    return ((static_cast<std::uint64_t>(x + kOffset) & kMask) << 42) |
           ((static_cast<std::uint64_t>(y + kOffset) & kMask) << 21) |
           (static_cast<std::uint64_t>(z + kOffset) & kMask);
}

std::size_t hashCell(std::uint64_t key, std::size_t mask) {
    key *= 0x9E3779B97F4A7C15ull;
    return static_cast<std::size_t>(key >> 32) & mask;
}

std::int64_t cellOf(float v, float inverseSize) {
    return static_cast<std::int64_t>(std::floor(v * inverseSize));
}

} // namespace

ParticleFluid::ParticleFluid(bool twoD) : m_twoD(twoD) {
    makeKernels();
}

void ParticleFluid::configure(const ParticleFluidSettings& settings) {
    const float spacing = m_settings.spacing;
    m_settings = settings;
    m_settings.spacing = std::max(settings.spacing, 1e-3f);
    m_settings.density = std::max(settings.density, 1e-6f);
    m_settings.viscosity = std::max(settings.viscosity, 0.0f);
    m_settings.cohesion = std::clamp(settings.cohesion, 0.0f, 1.0f);
    m_settings.friction = std::max(settings.friction, 0.0f);
    m_settings.iterations = std::clamp(settings.iterations, 1, 50);
    m_settings.substeps = std::clamp(settings.substeps, 1, 20);
    if (m_settings.spacing != spacing) {
        makeKernels();
    }
}

float ParticleFluid::particleVolume() const {
    const float d = m_settings.spacing;
    return m_twoD ? d * d : d * d * d;
}

void ParticleFluid::add(Vec3 position, Vec3 velocity, float age) {
    if (m_twoD) {
        position.z = 0.0f;
        velocity.z = 0.0f;
    }
    m_position.push_back(position);
    m_previous.push_back(position);
    m_velocity.push_back(velocity);
    m_age.push_back(age);
    m_packing.push_back(1.0f);
    m_pressure.push_back(0.0f);
}

void ParticleFluid::clear() {
    m_position.clear();
    m_previous.clear();
    m_velocity.clear();
    m_age.clear();
    m_packing.clear();
    m_pressure.clear();
    m_bodies.clear();
}

void ParticleFluid::push(const std::function<Vec3(Vec3, Vec3)>& change) {
    for (std::size_t i = 0; i < m_position.size(); ++i) {
        m_velocity[i] += change(m_position[i], m_velocity[i]);
        if (m_twoD) {
            m_velocity[i].z = 0.0f;
        }
    }
}

std::size_t ParticleFluid::removeIf(const std::function<bool(std::size_t)>& gone) {
    std::size_t kept = 0;
    const std::size_t count = m_position.size();
    for (std::size_t i = 0; i < count; ++i) {
        if (gone(i)) {
            continue;
        }
        if (kept != i) {
            m_position[kept] = m_position[i];
            m_previous[kept] = m_previous[i];
            m_velocity[kept] = m_velocity[i];
            m_age[kept] = m_age[i];
            m_packing[kept] = m_packing[i];
            m_pressure[kept] = m_pressure[i];
        }
        ++kept;
    }
    m_position.resize(kept);
    m_previous.resize(kept);
    m_velocity.resize(kept);
    m_age.resize(kept);
    m_packing.resize(kept);
    m_pressure.resize(kept);
    return count - kept;
}

// --- Kernels -----------------------------------------------------------------------------

/// How much a particle adds to the density at a distance from it.
float ParticleFluid::weight(float distance) const {
    const float k = std::max(1.0f - distance / m_range, 0.0f);
    return m_weightScale * k * k * k;
}

/// How fast that falls with distance. This has to be the exact slope of
/// weight(), or solving would put energy into the liquid.
float ParticleFluid::slope(float distance) const {
    const float k = std::max(1.0f - distance / m_range, 0.0f);
    return m_slopeScale * k * k;
}

ParticleFluid::Wall ParticleFluid::wallAt(float gap) const {
    const float at = std::clamp(gap / m_range, 0.0f, 1.0f) * static_cast<float>(kWallSamples);
    const auto i = std::min(static_cast<std::size_t>(at), kWallSamples - 1);
    const float t = at - static_cast<float>(i);
    const Wall& a = m_wall[i];
    const Wall& b = m_wall[i + 1];
    return {lerp(a.weight, b.weight, t), lerp(a.slope, b.slope, t), lerp(a.hold, b.hold, t)};
}

void ParticleFluid::makeKernels() {
    const float d = m_settings.spacing;
    m_range = d * (m_twoD ? 2.4f : 2.0f);
    // Fit the kernel to a grid of particles, which is what liquid at rest is like.
    m_weightScale = 1.0f;
    m_slopeScale = 3.0f / m_range;
    float total = 0.0f;
    float squares = 0.0f;
    float across = 0.0f;
    const int depth = m_twoD ? 0 : 2;
    for (int z = -depth; z <= depth; ++z) {
        for (int y = -2; y <= 2; ++y) {
            for (int x = -2; x <= 2; ++x) {
                const Vec3 to =
                    Vec3{static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)} * d;
                const float r = length(to);
                total += weight(r);
                if (r > 0.0f) {
                    squares += slope(r) * slope(r);
                    across += slope(r) * to.x * to.x / r;
                }
            }
        }
    }
    m_weightScale /= total;
    m_slopeScale /= total;
    across /= total;
    m_across = across;
    // Keeps lone particles from being thrown about: a tenth of what a whole
    // neighborhood contributes.
    m_relaxation = 0.1f * squares / (total * total);

    // A wall counts as liquid that fills the space behind it, so that liquid
    // rests against it as densely as anywhere else. Summed over thin sheets.
    const float volume = particleVolume();
    constexpr int kSteps = 48;
    const float ring = m_range / static_cast<float>(kSteps);
    const float sheet = m_range / static_cast<float>(kWallSamples);
    std::array<Wall, kWallSamples + 1> sheets{};
    for (std::size_t i = 0; i <= kWallSamples; ++i) {
        const float h = static_cast<float>(i) * sheet;
        for (int s = 0; s < kSteps; ++s) {
            const float a = (static_cast<float>(s) + 0.5f) * ring;
            const float r = std::sqrt(h * h + a * a);
            const float share = (m_twoD ? 2.0f : 2.0f * kPi * a) * ring / volume;
            sheets[i].weight += weight(r) * share;
            sheets[i].slope += slope(r) * h / r * share;
            sheets[i].hold += slope(r) * a * a / r * share * (m_twoD ? 1.0f : 0.5f) / across;
        }
    }
    m_wall[kWallSamples] = {};
    for (std::size_t i = kWallSamples; i-- > 0;) {
        const Wall& a = sheets[i];
        const Wall& b = sheets[i + 1];
        m_wall[i].weight = m_wall[i + 1].weight + 0.5f * (a.weight + b.weight) * sheet;
        m_wall[i].slope = m_wall[i + 1].slope + 0.5f * (a.slope + b.slope) * sheet;
        m_wall[i].hold = m_wall[i + 1].hold + 0.5f * (a.hold + b.hold) * sheet;
    }
}

// --- Neighbors ---------------------------------------------------------------------------

/// Puts particles that are close together next to each other in memory, and
/// fills the table that finds the ones in a cell.
void ParticleFluid::sortByCell() {
    const std::size_t count = m_moved.size();
    const float inverse = 1.0f / m_range;
    std::size_t buckets = 1024;
    while (buckets < count * 2) {
        buckets *= 2;
    }
    const std::size_t mask = buckets - 1;
    m_cell.resize(count);
    m_order.resize(count);
    parallelFor(count, 4 * kGrain, [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) {
            const Vec3 p = m_moved[i];
            m_cell[i] = cellKey(cellOf(p.x, inverse), cellOf(p.y, inverse), cellOf(p.z, inverse));
        }
    });
    m_cellStart.assign(buckets + 1, 0);
    for (std::size_t i = 0; i < count; ++i) {
        ++m_cellStart[hashCell(m_cell[i], mask) + 1];
    }
    std::partial_sum(m_cellStart.begin(), m_cellStart.end(), m_cellStart.begin());
    for (std::size_t i = 0; i < count; ++i) {
        m_order[m_cellStart[hashCell(m_cell[i], mask)]++] = static_cast<std::uint32_t>(i);
    }
    // Filling the buckets moved each start to the next one's.
    std::copy_backward(m_cellStart.begin(), m_cellStart.end() - 1, m_cellStart.end());
    m_cellStart[0] = 0;

    const auto reorder = [&](auto& values, auto& scratch) {
        scratch.resize(count);
        for (std::size_t i = 0; i < count; ++i) {
            scratch[i] = values[m_order[i]];
        }
        values.swap(scratch);
    };
    reorder(m_moved, m_sorted);
    reorder(m_position, m_sorted);
    reorder(m_velocity, m_sorted);
    reorder(m_stepStart, m_sorted);
    reorder(m_age, m_sortedValues);
    reorder(m_pressure, m_sortedValues);
    std::vector<std::uint64_t> cells(count);
    for (std::size_t i = 0; i < count; ++i) {
        cells[i] = m_cell[m_order[i]];
    }
    m_cell.swap(cells);
}

void ParticleFluid::findNeighbors() {
    const std::size_t count = m_moved.size();
    m_neighbors.resize(count * kMaxNeighbors);
    m_neighborCount.resize(count);
    const float inverse = 1.0f / m_range;
    // A little farther than the kernels reach, for what moves closer while solving.
    const float reach = m_range * 1.05f;
    const std::size_t mask = m_cellStart.size() - 2;
    const std::int64_t depth = m_twoD ? 0 : 1;
    parallelFor(count, kGrain, [&](std::size_t begin, std::size_t end) {
        const Vec3* moved = m_moved.data();
        const std::uint64_t* cells = m_cell.data();
        const std::uint32_t* starts = m_cellStart.data();
        // Particles in one cell are next to each other, and look into the same cells.
        // Filled through their pointers: growing a vector one by one takes a lock in
        // MSVC's Debug library, which makes the threads wait for each other.
        std::vector<Vec3> around(256);
        std::vector<std::uint32_t> numbers(256);
        std::vector<float> distances(256);
        std::size_t candidates = 0;
        std::uint64_t cell = 0;
        bool gathered = false;
        for (std::size_t i = begin; i < end; ++i) {
            const Vec3 p = moved[i];
            if (!gathered || cells[i] != cell) {
                gathered = true;
                cell = cells[i];
                candidates = 0;
                const std::int64_t cx = cellOf(p.x, inverse);
                const std::int64_t cy = cellOf(p.y, inverse);
                const std::int64_t cz = cellOf(p.z, inverse);
                for (std::int64_t z = cz - depth; z <= cz + depth; ++z) {
                    for (std::int64_t y = cy - 1; y <= cy + 1; ++y) {
                        for (std::int64_t x = cx - 1; x <= cx + 1; ++x) {
                            const std::uint64_t key = cellKey(x, y, z);
                            const std::size_t bucket = hashCell(key, mask);
                            const std::uint32_t first = starts[bucket];
                            const std::uint32_t last = starts[bucket + 1];
                            if (candidates + (last - first) > around.size()) {
                                const std::size_t room = 2 * (candidates + (last - first));
                                around.resize(room);
                                numbers.resize(room);
                                distances.resize(room);
                            }
                            Vec3* const to = around.data();
                            std::uint32_t* const number = numbers.data();
                            for (std::uint32_t j = first; j < last; ++j) {
                                if (cells[j] == key) { // other cells can share the bucket
                                    to[candidates] = moved[j];
                                    number[candidates++] = j;
                                }
                            }
                        }
                    }
                }
            }
            const Vec3* const them = around.data();
            const std::uint32_t* const number = numbers.data();
            float* const far = distances.data();
            for (std::size_t j = 0; j < candidates; ++j) {
                far[j] = lengthSquared(p - them[j]);
            }
            std::uint32_t* const out = m_neighbors.data() + i * kMaxNeighbors;
            std::uint32_t found = 0;
            for (std::size_t j = 0; j < candidates; ++j) {
                if (far[j] < reach * reach && number[j] != i && found < kMaxNeighbors) {
                    out[found++] = number[j];
                }
            }
            m_neighborCount[i] = found;
        }
    });
}

// --- Solids ------------------------------------------------------------------------------

float ParticleFluid::pushability(const FluidBody& body, Vec3 point, Vec3 normal) {
    if (body.inverseMass <= 0.0f) {
        return 0.0f;
    }
    const Vec3 arm = cross(point - body.center, normal);
    return body.inverseMass + dot(arm, body.turn(arm));
}

void ParticleFluid::pushBody(FluidBody& body, Vec3 point, Vec3 impulse) {
    const Vec3 torque = cross(point - body.center, impulse);
    body.velocity += impulse * body.inverseMass;
    body.angularVelocity += body.turn(torque);
    body.impulse += impulse;
    body.angularImpulse += torque;
}

/// Asks what solids are around, and puts the answer in order of particle.
void ParticleFluid::findContacts(FluidSolids* solids) {
    const std::size_t count = m_moved.size();
    m_foundContacts.clear();
    m_contacts.clear();
    m_stepBodies.clear();
    m_contactStart.assign(count + 1, 0);
    if (solids == nullptr) {
        return;
    }
    solids->findContacts({m_position, m_moved, m_range}, m_foundContacts, m_stepBodies);
    const auto distance = [&](const FluidContact& c) {
        return c.surface.distanceTo(m_moved[c.particle]);
    };
    std::ranges::stable_sort(m_foundContacts, [&](const FluidContact& a, const FluidContact& b) {
        return a.particle != b.particle ? a.particle < b.particle : distance(a) < distance(b);
    });
    // Where two solids meet flush, such as tiles of a floor, a particle over one
    // is also near the edge of the other. That edge is no wall, so leave out
    // surfaces whose nearest point is covered by a nearer surface.
    std::size_t first = 0; // of this particle's
    for (const FluidContact& c : m_foundContacts) {
        if (first < m_contacts.size() && m_contacts[first].particle != c.particle) {
            first = m_contacts.size();
        }
        const Vec3 nearest = m_moved[c.particle] - c.surface.normal * distance(c);
        const auto kept = m_contacts.begin() + static_cast<std::ptrdiff_t>(first);
        if (std::any_of(kept, m_contacts.end(), [&](const FluidContact& k) {
                return k.surface.distanceTo(nearest) < 0.05f * m_range;
            })) {
            continue;
        }
        m_contacts.push_back(c);
        ++m_contactStart[c.particle + 1];
        ++m_stepBodies[c.body].touching;
    }
    std::partial_sum(m_contactStart.begin(), m_contactStart.end(), m_contactStart.begin());
}

/// Keeps particles out of solids. One after another, so that a body hit by many
/// particles takes a share of each push and is not thrown about.
void ParticleFluid::solveContacts(float dt) {
    const float keepOut = 0.35f * m_settings.spacing;
    const float particleInverse = 1.0f / particleMass();
    for (const FluidContact& c : m_contacts) {
        Vec3& p = m_moved[c.particle];
        FluidBody& body = m_stepBodies[c.body];
        const Vec3 n = c.surface.normal;
        const Vec3 solid = body.velocityAt(p);
        const float gap = c.surface.distanceTo(p) - dot(solid, n) * dt;
        if (gap >= keepOut) {
            continue;
        }
        const float give = pushability(body, p, n);
        // `amount` is an impulse times dt.
        const float amount = (keepOut - gap) / (particleInverse + give);
        p += n * (amount * particleInverse);
        if (give > 0.0f) {
            pushBody(body, p, n * (-amount / dt));
        }
        if (m_settings.friction > 0.0f) {
            Vec3 slide = p - m_position[c.particle] - solid * dt;
            slide -= n * dot(slide, n);
            const float far = length(slide);
            if (far > 1e-7f) {
                const Vec3 along = slide / far;
                const float hold = std::min(m_settings.friction * amount * particleInverse, far) /
                                   (particleInverse + pushability(body, p, along));
                p -= along * (hold * particleInverse);
                if (give > 0.0f) {
                    pushBody(body, p, along * (hold / dt));
                }
            }
        }
    }
}

// --- Density -----------------------------------------------------------------------------

/// How far a contact's surface is from a particle, where its body is going.
float ParticleFluid::gapOf(const FluidContact& contact, float dt) const {
    const Vec3 p = m_moved[contact.particle];
    const FluidBody& body = m_stepBodies[contact.body];
    return std::max(
        contact.surface.distanceTo(p) - dot(body.velocityAt(p), contact.surface.normal) * dt, 0.0f);
}

/// One round of finding how dense the liquid is around each particle, and the
/// pressure that would correct it.
void ParticleFluid::solveDensity(float dt) {
    const std::size_t count = m_moved.size();
    // The most a particle may pull on its neighbors: as if the liquid were short
    // of its density by `cohesion`.
    const float mostPull = m_settings.cohesion / (m_relaxation * 11.0f);
    const float mass = particleMass();
    const float inverseRange = 1.0f / m_range;
    const float weightScale = m_weightScale;
    const float slopeScale = m_slopeScale;
    m_change.resize(count);
    parallelFor(count, kGrain, [&](std::size_t begin, std::size_t end) {
        const Vec3* moved = m_moved.data();
        // Plain pointers, because Debug builds on Windows check every access to a
        // std::array or std::vector.
        Around a;
        float* const ax = a.x.data();
        float* const ay = a.y.data();
        float* const az = a.z.data();
        for (std::size_t i = begin; i < end; ++i) {
            const Vec3 p = moved[i];
            const std::uint32_t* near = m_neighbors.data() + i * kMaxNeighbors;
            const std::uint32_t nearby = m_neighborCount[i];
            for (std::uint32_t n = 0; n < nearby; ++n) {
                const Vec3 q = moved[near[n]];
                ax[n] = p.x - q.x;
                ay[n] = p.y - q.y;
                az[n] = p.z - q.z;
            }
            float density = 0.0f;
            float squares = 0.0f;
            float x = 0.0f;
            float y = 0.0f;
            float z = 0.0f;
            for (std::uint32_t n = 0; n < nearby; ++n) {
                const float r = std::sqrt(ax[n] * ax[n] + ay[n] * ay[n] + az[n] * az[n] + kTiny);
                const float k = std::max(1.0f - r * inverseRange, 0.0f);
                density += k * k * k;
                const float s = k * k;
                squares += s * s;
                x += ax[n] * s / r;
                y += ay[n] * s / r;
                z += az[n] * s / r;
            }
            density = (density + 1.0f) * weightScale;
            squares *= slopeScale * slopeScale;
            Vec3 own = Vec3{x, y, z} * -slopeScale;
            for (std::uint32_t c = m_contactStart[i]; c < m_contactStart[i + 1]; ++c) {
                const FluidContact& contact = m_contacts[c];
                const Vec3 n = contact.surface.normal;
                const Wall wall = wallAt(gapOf(contact, dt));
                density += wall.weight;
                own += n * -wall.slope;
                // A light body gives way, so it takes less to part the two.
                const float give = pushability(m_stepBodies[contact.body], p, n);
                squares += wall.slope * wall.slope * std::min(give * mass, 1.0f);
            }
            m_packing[i] = density;
            // The total over all rounds is what must push rather than pull, so
            // later rounds can take back what earlier ones overdid. Without that,
            // liquid at rest seethes.
            const float before = m_pressure[i];
            const float error = (density - 1.0f) * kEase;
            m_pressure[i] =
                std::min(before - error / (squares + lengthSquared(own) + m_relaxation), mostPull);
            m_change[i] = m_pressure[i] - before;
        }
    });
}

/// Moves particles, and the bodies they press on, by `m_change` in pressure.
void ParticleFluid::applyPressure(float dt) {
    const std::size_t count = m_moved.size();
    const float mass = particleMass();
    const float inverseRange = 1.0f / m_range;
    const float slopeScale = m_slopeScale;
    m_shift.resize(count);
    parallelFor(count, kGrain, [&](std::size_t begin, std::size_t end) {
        const Vec3* moved = m_moved.data();
        const float* change = m_change.data();
        Around a;
        float* const ax = a.x.data();
        float* const ay = a.y.data();
        float* const az = a.z.data();
        float* const theirs = a.value.data();
        for (std::size_t i = begin; i < end; ++i) {
            const Vec3 p = moved[i];
            const std::uint32_t* near = m_neighbors.data() + i * kMaxNeighbors;
            const std::uint32_t nearby = m_neighborCount[i];
            for (std::uint32_t n = 0; n < nearby; ++n) {
                const Vec3 q = moved[near[n]];
                ax[n] = p.x - q.x;
                ay[n] = p.y - q.y;
                az[n] = p.z - q.z;
                theirs[n] = change[near[n]];
            }
            const float mine = change[i];
            float x = 0.0f;
            float y = 0.0f;
            float z = 0.0f;
            float closest = m_range;
            for (std::uint32_t n = 0; n < nearby; ++n) {
                const float r = std::sqrt(ax[n] * ax[n] + ay[n] * ay[n] + az[n] * az[n] + kTiny);
                const float k = std::max(1.0f - r * inverseRange, 0.0f);
                const float push = (mine + theirs[n]) * k * k / r;
                x += ax[n] * push;
                y += ay[n] * push;
                z += az[n] * push;
                closest = std::min(closest, r);
            }
            Vec3 shift = Vec3{x, y, z} * -slopeScale;
            if (closest < 1e-3f * m_range) {
                // On top of each other: part them, in a direction both agree on.
                for (std::uint32_t n = 0; n < nearby; ++n) {
                    if (lengthSquared(p - moved[near[n]]) < 1e-6f * m_range * m_range) {
                        const float side = i < near[n] ? 0.25f : -0.25f;
                        shift += Vec3{side, 0.1f * side, 0.0f} * m_settings.spacing;
                    }
                }
            }
            // The liquid that a wall stands in for would help hold this particle
            // up, too. Without that, liquid sinks along walls and rises between them.
            float held = 0.0f;
            for (std::uint32_t c = m_contactStart[i]; c < m_contactStart[i + 1]; ++c) {
                const FluidContact& contact = m_contacts[c];
                if (m_stepBodies[contact.body].inverseMass > 0.0f) {
                    continue; // would push the body the wrong way
                }
                const Vec3 n = contact.surface.normal;
                const float hold = std::min(wallAt(gapOf(contact, dt)).hold, 0.75f - held);
                held += hold;
                shift += (shift - n * dot(shift, n)) * (hold / (1.0f - hold));
            }
            m_shift[i] = shift;
        }
    });
    for (const FluidContact& c : m_contacts) {
        // What is behind the wall pushes as hard as the liquid here does.
        const Vec3 n = c.surface.normal;
        const float push = -2.0f * m_change[c.particle] * wallAt(gapOf(c, dt)).slope;
        m_shift[c.particle] += n * push;
        FluidBody& body = m_stepBodies[c.body];
        if (body.inverseMass > 0.0f) {
            pushBody(body, m_moved[c.particle], n * (-push * mass / dt));
        }
    }
    parallelFor(count, 4 * kGrain, [&](std::size_t begin, std::size_t end) {
        const float most = 0.5f * m_settings.spacing;
        for (std::size_t i = begin; i < end; ++i) {
            const float far = lengthSquared(m_shift[i]);
            m_moved[i] += far > most * most ? m_shift[i] * (most / std::sqrt(far)) : m_shift[i];
        }
    });
}

/// Keeps particles within the reach of the search for solids, or a hard hit
/// could push one through a wall that nobody knew was there.
void ParticleFluid::stayInSight(float dt) {
    parallelFor(m_moved.size(), 4 * kGrain, [&](std::size_t begin, std::size_t end) {
        const float most = 0.9f * m_range;
        for (std::size_t i = begin; i < end; ++i) {
            const Vec3 expected = m_position[i] + m_velocity[i] * dt;
            const Vec3 off = m_moved[i] - expected;
            const float far = lengthSquared(off);
            // Those that passed through something were already put back.
            if (far > most * most && m_contactStart[i] == m_contactStart[i + 1]) {
                m_moved[i] = expected + off * (most / std::sqrt(far));
            }
        }
    });
}

/// Gives back motion that pressure should not have taken.
///
/// Particles that slide past each other press harder on those they approach than
/// on those they leave, so pressure acts as friction between layers of liquid:
/// water would be as thick as syrup, whatever its viscosity. In a real liquid,
/// pressure is the same in all directions. This finds how far it was from that
/// around each particle, and undoes what the difference did. Pairs of particles
/// get opposite changes, so the liquid as a whole is not pushed.
void ParticleFluid::freeSwirls(float dt, float gravity) {
    const float freed = kFreed * (1.0f - m_settings.viscosity / kThick);
    if (freed <= 0.0f) {
        return;
    }
    const std::size_t count = m_moved.size();
    const float inverseRange = 1.0f / m_range;
    const float slopeScale = m_slopeScale;
    const float calm = std::max(kCalm * std::sqrt(gravity * m_settings.spacing), 1e-3f);
    m_strain.resize(count);
    parallelFor(count, kGrain, [&](std::size_t begin, std::size_t end) {
        const Vec3* moved = m_moved.data();
        const float* pressure = m_pressure.data();
        for (std::size_t i = begin; i < end; ++i) {
            const float speed = std::min(length(m_velocity[i]) / calm, 1.0f);
            const float share = freed * speed * speed * (3.0f - 2.0f * speed);
            const std::uint32_t* near = m_neighbors.data() + i * kMaxNeighbors;
            const std::uint32_t nearby = m_neighborCount[i];
            const Vec3 p = moved[i];
            const float mine = pressure[i];
            Strain s;
            for (std::uint32_t n = 0; n < nearby; ++n) {
                const Vec3 to = p - moved[near[n]];
                const float r = std::sqrt(lengthSquared(to) + kTiny);
                const float k = std::max(1.0f - r * inverseRange, 0.0f);
                const float push = (mine + pressure[near[n]]) * k * k / r;
                s.xx += to.x * to.x * push;
                s.yy += to.y * to.y * push;
                s.zz += to.z * to.z * push;
                s.xy += to.x * to.y * push;
                s.xz += to.x * to.z * push;
                s.yz += to.y * to.z * push;
            }
            const float dimensions = m_twoD ? 2.0f : 3.0f;
            const float even = (s.xx + s.yy + s.zz) / dimensions;
            s.xx -= even;
            s.yy -= even;
            s.zz -= m_twoD ? 0.0f : even;
            for (std::uint32_t c = m_contactStart[i]; c < m_contactStart[i + 1]; ++c) {
                // Nothing presses from behind a wall, which says nothing about friction.
                const Vec3 n = m_contacts[c].surface.normal;
                const Vec3 along{s.xx * n.x + s.xy * n.y + s.xz * n.z,
                                 s.xy * n.x + s.yy * n.y + s.yz * n.z,
                                 s.xz * n.x + s.yz * n.y + s.zz * n.z};
                const float rest = dot(along, n) / (dimensions - 1.0f);
                const float across = rest * dimensions;
                s.xx -= across * n.x * n.x - rest;
                s.yy -= across * n.y * n.y - rest;
                s.zz -= m_twoD ? 0.0f : across * n.z * n.z - rest;
                s.xy -= across * n.x * n.y;
                s.xz -= across * n.x * n.z;
                s.yz -= across * n.y * n.z;
            }
            const float scale = -0.5f * slopeScale * share;
            m_strain[i] = {s.xx * scale, s.yy * scale, s.zz * scale,
                           s.xy * scale, s.xz * scale, s.yz * scale};
        }
    });
    parallelFor(count, kGrain, [&](std::size_t begin, std::size_t end) {
        const Vec3* moved = m_moved.data();
        const Strain* strain = m_strain.data();
        const float scale = slopeScale / (m_across * dt);
        for (std::size_t i = begin; i < end; ++i) {
            const std::uint32_t* near = m_neighbors.data() + i * kMaxNeighbors;
            const std::uint32_t nearby = m_neighborCount[i];
            const Vec3 p = moved[i];
            const Strain a = strain[i];
            Vec3 sum;
            for (std::uint32_t n = 0; n < nearby; ++n) {
                const Strain& b = strain[near[n]];
                const Vec3 to = moved[near[n]] - p;
                const float r = std::sqrt(lengthSquared(to) + kTiny);
                const float k = std::max(1.0f - r * inverseRange, 0.0f);
                const float xy = a.xy + b.xy;
                const float xz = a.xz + b.xz;
                const float yz = a.yz + b.yz;
                sum += Vec3{(a.xx + b.xx) * to.x + xy * to.y + xz * to.z,
                            xy * to.x + (a.yy + b.yy) * to.y + yz * to.z,
                            xz * to.x + yz * to.y + (a.zz + b.zz) * to.z} *
                       (k * k / r);
            }
            m_velocity[i] += sum * scale;
        }
    });
}

/// Neighbors drag each other along. Thick liquids do it more than once.
void ParticleFluid::smoothVelocities() {
    const std::size_t count = m_position.size();
    float left = m_settings.viscosity;
    for (int pass = 0; pass < 8 && left > 0.0f; ++pass, left -= 1.0f) {
        const float share = std::min(left, 1.0f);
        parallelFor(count, kGrain, [&](std::size_t begin, std::size_t end) {
            for (std::size_t i = begin; i < end; ++i) {
                const std::uint32_t* near = m_neighbors.data() + i * kMaxNeighbors;
                Vec3 sum;
                float total = weight(0.0f);
                for (std::uint32_t n = 0; n < m_neighborCount[i]; ++n) {
                    const std::uint32_t j = near[n];
                    const float w = weight(length(m_moved[i] - m_moved[j]));
                    sum += (m_velocity[j] - m_velocity[i]) * w;
                    total += w;
                }
                m_shift[i] = m_velocity[i] + sum * (share / std::max(total, 1.0f));
            }
        });
        m_velocity.swap(m_shift);
    }
}

// --- Stepping ----------------------------------------------------------------------------

void ParticleFluid::step(float dt, Vec3 gravity, FluidSolids* solids) {
    m_bodies.clear();
    if (dt <= 0.0f) {
        return;
    }
    if (m_twoD) {
        gravity.z = 0.0f;
    }
    m_stepStart = m_position;
    if (!m_position.empty()) {
        const float h = dt / static_cast<float>(m_settings.substeps);
        for (int i = 0; i < m_settings.substeps; ++i) {
            substep(h, gravity, solids);
        }
    }
    m_previous.swap(m_stepStart);
    for (float& age : m_age) {
        age += dt;
    }
}

void ParticleFluid::substep(float dt, Vec3 gravity, FluidSolids* solids) {
    const std::size_t count = m_position.size();
    const float fastest = kMaxStep * m_range / dt;
    m_moved.resize(count);
    parallelFor(count, 4 * kGrain, [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) {
            Vec3& v = m_velocity[i];
            v += gravity * dt;
            const float speed = lengthSquared(v);
            if (speed > fastest * fastest) {
                v *= fastest / std::sqrt(speed);
            }
            m_moved[i] = m_position[i] + v * dt;
        }
    });
    sortByCell();
    findNeighbors();

    findContacts(solids);
    for (FluidBody& body : m_stepBodies) {
        if (body.inverseMass > 0.0f) {
            // Gravity pulls on it during this step, too, so it takes a push to stay up.
            body.velocity += gravity * (body.gravityScale * dt);
        }
    }

    solveContacts(dt);
    // Start from the pressure of the step before, which at rest is already right.
    m_change.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        m_pressure[i] = std::min(m_pressure[i], 0.0f) * kRemembered;
        m_change[i] = m_pressure[i];
    }
    applyPressure(dt);
    for (int i = 0; i < m_settings.iterations; ++i) {
        solveDensity(dt);
        applyPressure(dt);
        if (i + 1 == m_settings.iterations) {
            stayInSight(dt);
        }
        solveContacts(dt);
    }

    parallelFor(count, 4 * kGrain, [&](std::size_t begin, std::size_t end) {
        const float still = 1e-3f * m_settings.spacing;
        for (std::size_t i = begin; i < end; ++i) {
            const Vec3 far = m_moved[i] - m_position[i];
            m_velocity[i] = far / dt;
            // Liquid at rest stays at rest rather than creeping about.
            if (lengthSquared(far) < still * still) {
                m_moved[i] = m_position[i];
            }
        }
    });
    freeSwirls(dt, length(gravity));
    smoothVelocities();
    m_position.swap(m_moved);

    if (solids != nullptr) {
        solids->applyImpulses(m_stepBodies, dt);
    }
    for (const FluidBody& body : m_stepBodies) {
        const auto same =
            std::ranges::find_if(m_bodies, [&](const FluidBody& b) { return b.id == body.id; });
        if (same == m_bodies.end()) {
            m_bodies.push_back(body);
        } else {
            same->impulse += body.impulse;
            same->angularImpulse += body.angularImpulse;
            same->touching = std::max(same->touching, body.touching);
        }
    }
}

} // namespace splitter
