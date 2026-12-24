#include "splitter/core/Profiler.hpp"

#include <algorithm>
#include <format>
#include <limits>
#include <utility>

namespace splitter {

namespace {

thread_local Profiler* t_current = nullptr;

/// Average, worst, and calls of the last `frames` of a series whose next
/// frame would be number `count`.
template <typename Series>
void average(const Series& series, std::uint64_t count, std::size_t frames, ProfileRow& row) {
    if (frames == 0) {
        return;
    }
    for (std::size_t i = 1; i <= frames; ++i) {
        const auto at = static_cast<std::size_t>((count - i) % Profiler::kHistory);
        row.ms += static_cast<double>(series.ms[at]);
        row.worst = std::max(row.worst, static_cast<double>(series.ms[at]));
        row.calls += static_cast<double>(series.calls[at]);
    }
    row.ms /= static_cast<double>(frames);
    row.calls /= static_cast<double>(frames);
}

std::uint16_t clampCalls(std::uint32_t calls) {
    return static_cast<std::uint16_t>(
        std::min<std::uint32_t>(calls, std::numeric_limits<std::uint16_t>::max()));
}

} // namespace

std::string ProfileReport::text() const {
    if (frames == 0) {
        return "No frames were measured.";
    }
    std::string out =
        std::format("Average of {} frames: {:.2f} ms per frame ({:.0f} fps), worst "
                    "{:.2f} ms. CPU work {:.2f} ms",
                    frames, frameMs, frameMs > 0.0 ? 1000.0 / frameMs : 0.0, worstFrameMs, cpuMs);
    out += gpu.empty() ? std::string(", GPU not measured.\n")
                       : std::format(", GPU work {:.2f} ms.\n", gpuMs);
    const auto table = [&out](std::string_view title, const std::vector<ProfileRow>& rows) {
        out += std::format("{:<44}{:>9}{:>9}{:>8}\n", title, "ms", "worst", "calls");
        for (const ProfileRow& row : rows) {
            const std::string name =
                std::string(static_cast<std::size_t>(row.depth) * 2, ' ') + row.name;
            out +=
                std::format("{:<44}{:>9.3f}{:>9.3f}{:>8.1f}\n", name, row.ms, row.worst, row.calls);
        }
    };
    table("CPU", cpu);
    if (!gpu.empty()) {
        table("GPU", gpu);
    }
    return out;
}

Profiler::Profiler() {
    clear();
}

Profiler::~Profiler() = default;

void Profiler::clear() {
    m_nodes.clear();
    m_nodes.emplace_back();
    m_stack.clear();
    m_waited = 0.0;
    m_frameCount = 0;
    m_gpuRows.clear();
    m_gpuFrameCount = 0;
}

void Profiler::nextFrame() {
    const auto now = Clock::now();
    if (m_recording) {
        leaveTo(0);
        const auto at = static_cast<std::size_t>(m_frameCount % kHistory);
        const double ms = std::chrono::duration<double, std::milli>(now - m_frameStart).count();
        if (!m_skip) {
            m_frames[at] = {static_cast<float>(ms), static_cast<float>(m_waited)};
        }
        for (Node& node : m_nodes) {
            if (node.series && !m_skip) {
                node.series->ms[at] = static_cast<float>(node.ms);
                node.series->calls[at] = clampCalls(node.calls);
            }
            node.ms = 0.0;
            node.calls = 0;
        }
        m_frameCount += m_skip ? 0 : 1;
    }
    m_skip = false;
    if (m_enabled && !m_recording) {
        clear();
    }
    m_recording = m_enabled;
    m_waited = 0.0;
    m_frameStart = now;
}

void Profiler::push(std::string_view name, bool wait, bool manual) {
    if (!m_recording) {
        return;
    }
    const std::size_t parent = m_stack.empty() ? 0 : m_stack.back().node;
    // Few children each, so looking through them beats hashing.
    std::size_t node = 0;
    for (const std::size_t child : m_nodes[parent].children) {
        if (m_nodes[child].name == name) {
            node = child;
            break;
        }
    }
    if (node == 0) {
        node = m_nodes.size();
        Node added;
        added.name = name;
        added.wait = wait;
        added.series = std::make_unique<Series>();
        m_nodes.push_back(std::move(added));
        m_nodes[parent].children.push_back(node);
    }
    ++m_nodes[node].calls;
    m_stack.push_back({node, Clock::now(), manual});
}

void Profiler::enter(std::string_view name, bool wait) {
    push(name, wait, false);
}

void Profiler::beginManual(std::string_view name) {
    push(name, false, true);
}

bool Profiler::finishManual() {
    if (m_stack.empty() || !m_stack.back().manual) {
        return false;
    }
    leave();
    return true;
}

void Profiler::leave() {
    if (m_stack.empty()) {
        return;
    }
    const Open open = m_stack.back();
    m_stack.pop_back();
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - open.start).count();
    m_nodes[open.node].ms += ms;
    if (m_nodes[open.node].wait) {
        m_waited += ms;
    }
}

void Profiler::leaveTo(std::size_t depth) {
    while (m_stack.size() > depth) {
        leave();
    }
}

void Profiler::addGpuFrame(std::span<const GpuPassTime> passes) {
    if (!m_recording) {
        return;
    }
    const auto at = static_cast<std::size_t>(m_gpuFrameCount % kHistory);
    for (GpuRow& row : m_gpuRows) {
        row.series->ms[at] = 0.0f;
        row.series->calls[at] = 0;
    }
    std::size_t next = 0; // where a pass not seen before belongs, after the one before it
    for (const GpuPassTime& pass : passes) {
        auto row = std::ranges::find(m_gpuRows, pass.name, &GpuRow::name);
        if (row == m_gpuRows.end()) {
            row = m_gpuRows.insert(m_gpuRows.begin() + static_cast<std::ptrdiff_t>(next),
                                   GpuRow{pass.name, pass.wait, std::make_unique<Series>()});
        }
        next = static_cast<std::size_t>(row - m_gpuRows.begin()) + 1;
        row->series->ms[at] += static_cast<float>(pass.ms);
        ++row->series->calls[at];
    }
    ++m_gpuFrameCount;
}

void Profiler::addRows(ProfileReport& report, std::size_t node, int depth,
                       std::size_t frames) const {
    for (const std::size_t child : m_nodes[node].children) {
        ProfileRow row;
        row.name = m_nodes[child].name;
        row.depth = depth;
        row.wait = m_nodes[child].wait;
        average(*m_nodes[child].series, m_frameCount, frames, row);
        if (row.calls > 0.0) {
            report.cpu.push_back(std::move(row));
            addRows(report, child, depth + 1, frames);
        }
    }
}

ProfileReport Profiler::report(double seconds) const {
    ProfileReport report;
    const auto known = static_cast<std::size_t>(std::min<std::uint64_t>(m_frameCount, kHistory));
    double total = 0.0;
    double waited = 0.0;
    while (report.frames < known && (report.frames == 0 || total < seconds * 1000.0)) {
        ++report.frames;
        const FrameTime& frame =
            m_frames[static_cast<std::size_t>((m_frameCount - report.frames) % kHistory)];
        total += static_cast<double>(frame.ms);
        waited += static_cast<double>(frame.wait);
        report.worstFrameMs = std::max(report.worstFrameMs, static_cast<double>(frame.ms));
    }
    if (report.frames == 0) {
        return report;
    }
    const auto count = static_cast<double>(report.frames);
    report.frameMs = total / count;
    report.cpuMs = (total - waited) / count;
    addRows(report, 0, 0, report.frames);
    double named = 0.0;
    for (const ProfileRow& row : report.cpu) {
        named += row.depth == 0 ? row.ms : 0.0;
    }
    ProfileRow other;
    other.name = "Everything else";
    other.ms = std::max(report.frameMs - named, 0.0);
    other.worst = other.ms;
    other.calls = 1.0;
    report.cpu.push_back(std::move(other));

    const std::size_t gpuFrames =
        std::min(report.frames,
                 static_cast<std::size_t>(std::min<std::uint64_t>(m_gpuFrameCount, kHistory)));
    for (const GpuRow& gpu : m_gpuRows) {
        ProfileRow row;
        row.name = gpu.name;
        row.wait = gpu.wait;
        average(*gpu.series, m_gpuFrameCount, gpuFrames, row);
        if (row.calls > 0.0) {
            report.gpuMs += row.wait ? 0.0 : row.ms;
            report.gpu.push_back(std::move(row));
        }
    }
    return report;
}

std::vector<Profiler::FrameTime> Profiler::history() const {
    const auto known = static_cast<std::size_t>(std::min<std::uint64_t>(m_frameCount, kHistory));
    std::vector<FrameTime> out;
    out.reserve(known);
    for (std::size_t i = known; i > 0; --i) {
        out.push_back(m_frames[static_cast<std::size_t>((m_frameCount - i) % kHistory)]);
    }
    return out;
}

Profiler* Profiler::current() {
    return t_current;
}

Profiler::Use::Use(Profiler& profiler) : m_previous(t_current) {
    t_current = &profiler;
}

Profiler::Use::~Use() {
    t_current = m_previous;
}

} // namespace splitter
