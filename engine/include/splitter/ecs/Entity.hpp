#pragma once

#include <cstdint>

namespace splitter {

/// A handle to an entity in a World: a slot index plus a generation counter.
/// When an entity is destroyed its slot is reused with a higher generation,
/// so stale handles are detected instead of silently pointing at a new entity.
struct Entity {
    std::uint32_t index = kInvalidIndex;
    std::uint32_t generation = 0;

    static constexpr std::uint32_t kInvalidIndex = 0xFFFFFFFFu;

    [[nodiscard]] constexpr bool valid() const { return index != kInvalidIndex; }

    /// Packs into one integer (for Lua, debug output, and hashing).
    [[nodiscard]] constexpr std::uint64_t toBits() const {
        return (static_cast<std::uint64_t>(generation) << 32) | index;
    }
    static constexpr Entity fromBits(std::uint64_t bits) {
        return {static_cast<std::uint32_t>(bits & 0xFFFFFFFFu),
                static_cast<std::uint32_t>(bits >> 32)};
    }

    friend constexpr bool operator==(Entity, Entity) = default;
};

inline constexpr Entity kNullEntity{};

} // namespace splitter
