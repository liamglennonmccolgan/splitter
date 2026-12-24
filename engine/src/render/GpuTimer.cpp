#include "render/GpuTimer.hpp"

#include "splitter/core/Log.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <utility>

namespace splitter::detail {

namespace {

/// A moment's rest between looks at a fence. SDL_WaitForGPUFences would be the
/// obvious way to wait, but on Direct3D 12 it keeps the game from submitting
/// work until it returns.
void rest() {
#ifdef _WIN32
    // The shortest sleep on Windows is about half a millisecond, longer than many passes.
    std::this_thread::yield();
#else
    SDL_DelayNS(20'000);
#endif
}

} // namespace

GpuTimer::GpuTimer(SDL_GPUDevice* device) : m_device(device), m_thread([this] { run(); }) {}

GpuTimer::~GpuTimer() {
    {
        const std::lock_guard lock(m_mutex);
        m_stop = true;
    }
    m_wake.notify_one();
    m_thread.join();
    for (const Pending& pending : m_pending) {
        if (pending.fence != nullptr) {
            m_finished.push_back(pending.fence);
        }
    }
    m_pending.clear();
    releaseFences();
}

void GpuTimer::submit(SDL_GPUCommandBuffer* commands, std::string name, bool wait) {
    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(commands);
    if (fence == nullptr) {
        log::error("SDL_SubmitGPUCommandBufferAndAcquireFence failed: {}", SDL_GetError());
        return;
    }
    {
        const std::lock_guard lock(m_mutex);
        m_pending.push_back({fence, std::move(name), wait, Clock::now()});
    }
    m_wake.notify_one();
}

void GpuTimer::mark(std::string name, bool wait) {
    if (SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(m_device)) {
        submit(commands, std::move(name), wait);
    }
}

void GpuTimer::endFrame() {
    {
        const std::lock_guard lock(m_mutex);
        m_pending.push_back({});
    }
    m_wake.notify_one();
}

std::vector<std::vector<GpuPassTime>> GpuTimer::take() {
    releaseFences();
    const std::lock_guard lock(m_mutex);
    return std::exchange(m_done, {});
}

void GpuTimer::finish() {
    std::unique_lock lock(m_mutex);
    m_idle.wait(lock, [this] { return m_pending.empty(); });
}

void GpuTimer::releaseFences() {
    std::vector<SDL_GPUFence*> finished;
    {
        const std::lock_guard lock(m_mutex);
        finished.swap(m_finished);
    }
    for (SDL_GPUFence* fence : finished) {
        SDL_ReleaseGPUFence(m_device, fence);
    }
}

void GpuTimer::run() {
    Clock::time_point last{};
    std::vector<GpuPassTime> frame;
    std::unique_lock lock(m_mutex);
    while (true) {
        m_wake.wait(lock, [this] { return m_stop || !m_pending.empty(); });
        if (m_stop) {
            return;
        }
        // Stays in the queue meanwhile, so that finish() waits for it. Others only
        // add to the end, which leaves references to a deque's items intact.
        const Pending& next = m_pending.front();
        if (next.fence == nullptr) {
            m_done.push_back(std::exchange(frame, {}));
        } else {
            lock.unlock();
            while (!m_stop && !SDL_QueryGPUFence(m_device, next.fence)) {
                rest();
            }
            const auto now = Clock::now();
            lock.lock();
            if (m_stop) {
                return;
            }
            const auto start = std::max(last, next.submitted);
            frame.push_back(
                {next.name,
                 std::max(std::chrono::duration<double, std::milli>(now - start).count(), 0.0),
                 next.wait});
            last = now;
            m_finished.push_back(next.fence);
        }
        m_pending.pop_front();
        if (m_pending.empty()) {
            m_idle.notify_all();
        }
    }
}

} // namespace splitter::detail
