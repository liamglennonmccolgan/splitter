#pragma once
// Measuring where a frame's time goes. See "Profiling" in docs/ARCHITECTURE.md.

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace splitter {

/// One line of a profile: a named piece of work, averaged over some frames.
struct ProfileRow {
    std::string name;
    /// 0 for the largest pieces, 1 for the parts of the row above, and so on.
    int depth = 0;
    /// Milliseconds per frame, with everything inside it.
    double ms = 0.0;
    /// The most it took in one frame.
    double worst = 0.0;
    /// How often it ran per frame.
    double calls = 0.0;
    /// Waiting (for the screen) rather than work.
    bool wait = false;
};

/// How long the GPU took for one pass of a frame.
struct GpuPassTime {
    std::string name;
    double ms = 0.0;
    bool wait = false;
};

struct ProfileReport {
    /// Frames averaged. 0 means nothing has been measured yet.
    std::size_t frames = 0;
    /// From the start of one frame to the start of the next.
    double frameMs = 0.0;
    double worstFrameMs = 0.0;
    /// The part of frameMs that was not spent waiting for the screen.
    double cpuMs = 0.0;
    /// The sum of the GPU's passes, without the wait. 0 if the GPU was not timed.
    double gpuMs = 0.0;
    std::vector<ProfileRow> cpu;
    std::vector<ProfileRow> gpu;

    /// A table to read in a terminal.
    [[nodiscard]] std::string text() const;
};

/// Adds up the time spent in named scopes, frame by frame, and remembers the
/// last kHistory frames. Off by default; then a scope costs one comparison.
///
/// Game owns one and makes it current() while it runs, so engine and game code
/// only declare what they do:
///
///     void updateEnemies() {
///         ProfileScope scope("Enemies");
///         ...
///     }
///
/// Scopes inside scopes become a tree. Only the thread that runs the game is
/// measured: scopes on other threads do nothing.
class Profiler {
public:
    static constexpr std::size_t kHistory = 240;

    Profiler();
    ~Profiler();
    Profiler(const Profiler&) = delete;
    Profiler& operator=(const Profiler&) = delete;

    /// Takes effect at the next nextFrame(). Turning it on forgets old frames.
    void setEnabled(bool enabled) { m_enabled = enabled; }
    [[nodiscard]] bool enabled() const { return m_enabled; }
    /// Whether scopes are measured right now.
    [[nodiscard]] bool recording() const { return m_recording; }

    /// Ends one frame and starts the next. Game calls it.
    void nextFrame();
    /// Leaves the current frame out: something ran in it that games do not do,
    /// such as saving a screenshot.
    void skipFrame() { m_skip = true; }

    /// Starts a piece of work inside the current one. Prefer ProfileScope.
    /// Pieces with the same name in the same place are added up.
    void enter(std::string_view name, bool wait = false);
    void leave();
    /// The same for scripts, which may forget to finish: finishManual() only
    /// ends what beginManual() started (false if there is no such piece), and
    /// the enclosing ProfileScope ends whatever was left open.
    void beginManual(std::string_view name);
    bool finishManual();
    [[nodiscard]] std::size_t depth() const { return m_stack.size(); }
    /// Leaves scopes until only `depth` are open.
    void leaveTo(std::size_t depth);

    /// Adds one frame of GPU times. They arrive some frames late.
    void addGpuFrame(std::span<const GpuPassTime> passes);

    /// Averages over the last `seconds`, but at least one frame.
    [[nodiscard]] ProfileReport report(double seconds = 1.0) const;
    /// Milliseconds of the last frames, oldest first: whole frames, and the
    /// part of each spent waiting.
    struct FrameTime {
        float ms = 0.0f;
        float wait = 0.0f;
    };
    [[nodiscard]] std::vector<FrameTime> history() const;

    /// The profiler of the game running on this thread, or nullptr.
    [[nodiscard]] static Profiler* current();

    /// Makes a profiler current() until destroyed.
    class Use {
    public:
        explicit Use(Profiler& profiler);
        ~Use();
        Use(const Use&) = delete;
        Use& operator=(const Use&) = delete;

    private:
        Profiler* m_previous;
    };

private:
    using Clock = std::chrono::steady_clock;

    struct Series {
        std::array<float, kHistory> ms{};
        std::array<std::uint16_t, kHistory> calls{};
    };
    struct Node {
        std::string name;
        bool wait = false;
        std::vector<std::size_t> children;
        double ms = 0.0; ///< so far this frame
        std::uint32_t calls = 0;
        std::unique_ptr<Series> series;
    };
    struct Open {
        std::size_t node = 0;
        Clock::time_point start;
        bool manual = false;
    };
    struct GpuRow {
        std::string name;
        bool wait = false;
        std::unique_ptr<Series> series;
    };

    void push(std::string_view name, bool wait, bool manual);
    void clear();
    void addRows(ProfileReport& report, std::size_t node, int depth, std::size_t frames) const;

    bool m_enabled = false;
    bool m_recording = false;
    bool m_skip = false;
    std::vector<Node> m_nodes; ///< the first is the frame itself
    std::vector<Open> m_stack;
    Clock::time_point m_frameStart;
    double m_waited = 0.0; ///< so far this frame
    std::array<FrameTime, kHistory> m_frames{};
    std::uint64_t m_frameCount = 0;
    std::vector<GpuRow> m_gpuRows;
    std::uint64_t m_gpuFrameCount = 0;
};

/// Measures from here to the end of the block. Does nothing (and costs next
/// to nothing) unless a game with a running Profiler is on this thread.
class ProfileScope {
public:
    explicit ProfileScope(std::string_view name, bool wait = false) {
        Profiler* profiler = Profiler::current();
        if (profiler != nullptr && profiler->recording()) {
            m_profiler = profiler;
            m_depth = profiler->depth();
            profiler->enter(name, wait);
        }
    }
    ~ProfileScope() {
        if (m_profiler != nullptr) {
            m_profiler->leaveTo(m_depth);
        }
    }
    ProfileScope(const ProfileScope&) = delete;
    ProfileScope& operator=(const ProfileScope&) = delete;

private:
    Profiler* m_profiler = nullptr;
    std::size_t m_depth = 0;
};

} // namespace splitter
