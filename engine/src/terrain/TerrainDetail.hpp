#pragma once
// Private: helpers shared by the terrain module's files.

#include "splitter/terrain/TerrainData.hpp"

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>

namespace splitter::detail {

/// The box around the whole ground, in its own space. Reads every sample.
Aabb groundBounds(const TerrainData& data);

/// Whether the triangle at a place is cut away.
bool isHole(const TerrainData& data, int holes, float x, float z);

/// FNV-1a over plain values.
class IdHash {
public:
    template <typename T>
        requires std::is_arithmetic_v<T>
    IdHash& add(T value) {
        return bytes(&value, sizeof(value));
    }
    IdHash& add(Vec2 v) { return add(v.x).add(v.y); }
    IdHash& add(Vec3 v) { return add(v.x).add(v.y).add(v.z); }
    IdHash& add(std::string_view s) { return bytes(s.data(), s.size()).add(s.size()); }
    [[nodiscard]] std::uint64_t value() const { return m_hash == 0 ? 1 : m_hash; }

private:
    IdHash& bytes(const void* data, std::size_t size) {
        const auto* p = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0; i < size; ++i) {
            m_hash = (m_hash ^ p[i]) * 1099511628211ull;
        }
        return *this;
    }

    std::uint64_t m_hash = 14695981039346656037ull;
};

/// A well-mixed random number in 0..1 that depends only on its inputs.
inline float hashedRandom(int x, int z, int seed, std::uint32_t which) {
    std::uint32_t h = static_cast<std::uint32_t>(x) * 0x8DA6B343u ^
                      static_cast<std::uint32_t>(z) * 0xD8163841u ^
                      static_cast<std::uint32_t>(seed) * 0xCB1AB31Fu ^ which * 0x165667B1u;
    h = (h ^ (h >> 16)) * 0x85EBCA6Bu;
    h = (h ^ (h >> 13)) * 0xC2B2AE35u;
    h ^= h >> 16;
    return static_cast<float>(h >> 8) / 16777216.0f;
}

} // namespace splitter::detail
