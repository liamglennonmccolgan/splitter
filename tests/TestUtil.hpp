#pragma once
// Helpers shared by tests.

#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>

namespace test {

/// Root of the source tree, for reading sample assets.
inline std::string sourceDir() {
    return SPLITTER_SOURCE_DIR;
}

/// A fresh, empty directory under the system temp folder, removed on destruction.
/// The name gets a random suffix, so test cases that CTest runs in parallel
/// processes never share (and delete) each other's folders.
class TempDir {
public:
    explicit TempDir(const std::string& name)
        : m_path(std::filesystem::temp_directory_path() /
                 ("splitter-test-" + name + "-" + std::to_string(std::random_device{}()))) {
        std::filesystem::remove_all(m_path);
        std::filesystem::create_directories(m_path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(m_path, ec);
    }
    [[nodiscard]] std::string path() const { return m_path.generic_string(); }

    void write(const std::string& relative, const std::string& contents) const {
        const auto file = m_path / relative;
        std::filesystem::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary) << contents;
    }

    /// Moves a file's modification time forward, so hot reload notices the
    /// change even on filesystems with coarse timestamps.
    void touchLater(const std::string& relative, int seconds = 2) const {
        const auto file = m_path / relative;
        std::filesystem::last_write_time(file, std::filesystem::last_write_time(file) +
                                                   std::chrono::seconds(seconds));
    }

private:
    std::filesystem::path m_path;
};

} // namespace test
