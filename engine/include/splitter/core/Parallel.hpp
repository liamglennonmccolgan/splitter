#pragma once
// Splitting a loop over the machine's cores.

#include <cstddef>
#include <functional>

namespace splitter {

/// Calls `body(begin, end)` for pieces of 0..count, on several threads at once,
/// and returns when all are done. Pieces hold at least `grain` items, so small
/// loops stay on the calling thread, as does everything in web builds and
/// inside another parallelFor.
///
/// Pieces run in any order. For the same result on every machine, let each item
/// write only what belongs to it.
void parallelFor(std::size_t count, std::size_t grain,
                 const std::function<void(std::size_t begin, std::size_t end)>& body);

} // namespace splitter
