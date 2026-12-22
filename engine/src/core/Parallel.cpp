#include "splitter/core/Parallel.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

namespace splitter {

namespace {

/// Whether this thread is already running a piece of a loop.
thread_local bool t_insideLoop = false;

#if !defined(__EMSCRIPTEN__) || defined(__EMSCRIPTEN_PTHREADS__)

/// Threads that wait for loops to help with. Started by the first loop worth it.
class Workers {
public:
    Workers() {
        const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
        for (unsigned i = 0; i + 1 < std::min(cores, 8u); ++i) {
            m_threads.emplace_back([this] { work(); });
        }
    }

    ~Workers() {
        {
            const std::scoped_lock lock(m_mutex);
            m_quit = true;
        }
        m_wake.notify_all();
        for (std::thread& thread : m_threads) {
            thread.join();
        }
    }

    Workers(const Workers&) = delete;
    Workers& operator=(const Workers&) = delete;

    [[nodiscard]] std::size_t threads() const { return m_threads.size() + 1; }

    void run(std::size_t count, std::size_t piece,
             const std::function<void(std::size_t, std::size_t)>& body) {
        const std::scoped_lock oneLoop(m_loop);
        {
            const std::scoped_lock lock(m_mutex);
            m_body = &body;
            m_count = count;
            m_piece = piece;
            m_next.store(0, std::memory_order_relaxed);
            m_busy = m_threads.size();
            ++m_generation;
        }
        m_wake.notify_all();
        takePieces(body, count, piece);
        std::unique_lock lock(m_mutex);
        m_done.wait(lock, [this] { return m_busy == 0; });
        m_body = nullptr;
    }

private:
    void takePieces(const std::function<void(std::size_t, std::size_t)>& body, std::size_t count,
                    std::size_t piece) {
        t_insideLoop = true;
        for (std::size_t begin = m_next.fetch_add(piece); begin < count;
             begin = m_next.fetch_add(piece)) {
            body(begin, std::min(begin + piece, count));
        }
        t_insideLoop = false;
    }

    void work() {
        std::size_t seen = 0;
        std::unique_lock lock(m_mutex);
        while (true) {
            m_wake.wait(lock, [&] { return m_quit || m_generation != seen; });
            if (m_quit) {
                return;
            }
            seen = m_generation;
            const auto* body = m_body;
            const std::size_t count = m_count;
            const std::size_t piece = m_piece;
            lock.unlock();
            takePieces(*body, count, piece);
            lock.lock();
            if (--m_busy == 0) {
                m_done.notify_one();
            }
        }
    }

    std::vector<std::thread> m_threads;
    std::mutex m_loop; ///< held by the loop being run
    std::mutex m_mutex;
    std::condition_variable m_wake;
    std::condition_variable m_done;
    const std::function<void(std::size_t, std::size_t)>* m_body = nullptr;
    std::size_t m_count = 0;
    std::size_t m_piece = 1;
    std::atomic<std::size_t> m_next{0};
    std::size_t m_busy = 0;
    std::size_t m_generation = 0;
    bool m_quit = false;
};

#endif

} // namespace

void parallelFor(std::size_t count, std::size_t grain,
                 const std::function<void(std::size_t begin, std::size_t end)>& body) {
    if (count == 0) {
        return;
    }
    grain = std::max<std::size_t>(grain, 1);
#if !defined(__EMSCRIPTEN__) || defined(__EMSCRIPTEN_PTHREADS__)
    if (!t_insideLoop && count >= 2 * grain) {
        static Workers workers;
        if (workers.threads() > 1) {
            // More pieces than threads, so one slow piece does not hold up the rest.
            workers.run(count, std::max(grain, count / (workers.threads() * 4) + 1), body);
            return;
        }
    }
#endif
    const bool nested = t_insideLoop;
    t_insideLoop = true;
    body(0, count);
    t_insideLoop = nested;
}

} // namespace splitter
