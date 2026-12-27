#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace splitter::fs {

/// Reads a whole file. Returns nullopt (and logs) if it cannot be read.
/// Goes through SDL so it also works inside Android APKs and on the web.
std::optional<std::string> readFile(const std::string& path);

/// Writes `contents` to `path`, replacing the file. Returns false on failure.
bool writeFile(const std::string& path, std::string_view contents);

/// Last-modified time in nanoseconds, or nullopt if the file does not exist.
/// Used for hot reload; the absolute value is meaningless, only changes matter.
std::optional<std::int64_t> lastWriteTime(const std::string& path);

/// The files in a folder and the folders in it, as sorted paths from it with forward slashes.
/// Empty if there is no such folder.
std::vector<std::string> listFiles(const std::string& folder);

} // namespace splitter::fs
