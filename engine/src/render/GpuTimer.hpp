#pragma once
// Private: how long the GPU takes for each pass.
//
// SDL's GPU API has no timestamp queries (as of 3.4), so nothing can ask the GPU
// itself when a pass began and ended. Instead, each pass goes into a command
// buffer of its own, and a thread notes when the GPU reports each one finished.
// The GPU works through them in order, so a pass took from when the one before it
// finished (or from when it was handed over, if the GPU was idle) until its own
// finish. That includes a little overhead, some hundredths of a millisecond a
// pass, and keeps the GPU from overlapping passes, so passes are only split
// while the profiler is on.

#include "splitter/core/Profiler.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct SDL_GPUCommandBuffer;
struct SDL_GPUDevice;
struct SDL_GPUFence;

namespace splitter::detail {

class GpuTimer {
public:
    explicit GpuTimer(SDL_GPUDevice* device);
    /// Destroy it before the device.
    ~GpuTimer();
    GpuTimer(const GpuTimer&) = delete;
    GpuTimer& operator=(const GpuTimer&) = delete;

    /// Submits the command buffer and times it as `name`.
    void submit(SDL_GPUCommandBuffer* commands, std::string name, bool wait = false);
    /// Times whatever was submitted without this timer since its last submit().
    void mark(std::string name, bool wait = false);
    void endFrame();

    /// The frames that have finished since the last call. Does not wait.
    [[nodiscard]] std::vector<std::vector<GpuPassTime>> take();
    /// Waits for the GPU to finish everything handed over so far (tests).
    void finish();

private:
    using Clock = std::chrono::steady_clock;
    struct Pending {
        SDL_GPUFence* fence = nullptr; ///< null ends a frame
        std::string name;
        bool wait = false;
        Clock::time_point submitted;
    };

    void run();
    void releaseFences();

    SDL_GPUDevice* m_device;
    std::mutex m_mutex;
    std::condition_variable m_wake;
    std::condition_variable m_idle;
    std::deque<Pending> m_pending;
    std::vector<std::vector<GpuPassTime>> m_done;
    /// Seen finished. The thread that draws releases them.
    std::vector<SDL_GPUFence*> m_finished;
    std::atomic<bool> m_stop = false;
    std::thread m_thread; ///< last, so it starts when the rest exists
};

} // namespace splitter::detail
