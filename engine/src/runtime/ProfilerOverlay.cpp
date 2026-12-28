#include "runtime/ProfilerOverlay.hpp"

#include "splitter/render/Renderer3D.hpp"
#include "splitter/render/Text.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <optional>

namespace splitter {

namespace {

/// Above any layer a game would use.
constexpr int kLayer = 1'000'000;
constexpr double kRefreshSeconds = 0.5;
/// Rows that never took this many milliseconds are left out. The log has all of them.
constexpr double kSmallest = 0.02;
constexpr float kMargin = 8.0f;

constexpr Color kText{0.93f, 0.94f, 0.96f, 1.0f};
constexpr Color kDim{0.62f, 0.66f, 0.72f, 1.0f};
constexpr Color kPanel{0.05f, 0.06f, 0.08f, 0.85f};
constexpr Color kWork{0.36f, 0.72f, 0.95f, 1.0f};
constexpr Color kSlow{0.98f, 0.62f, 0.22f, 1.0f};
constexpr Color kWait{0.36f, 0.40f, 0.46f, 1.0f};

/// The row without parts of its own that took longest, or none.
std::size_t costliest(const std::vector<ProfileRow>& rows) {
    std::size_t best = rows.size();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const bool leaf = i + 1 == rows.size() || rows[i + 1].depth <= rows[i].depth;
        if (leaf && !rows[i].wait && (best == rows.size() || rows[i].ms > rows[best].ms)) {
            best = i;
        }
    }
    return best;
}

} // namespace

void ProfilerOverlay::Mesh::quad(Rect area, Color color, Rect uv) {
    const int first = static_cast<int>(vertices.size());
    vertices.push_back({{area.x, area.y}, color, {uv.x, uv.y}});
    vertices.push_back({{area.x + area.w, area.y}, color, {uv.x + uv.w, uv.y}});
    vertices.push_back({{area.x + area.w, area.y + area.h}, color, {uv.x + uv.w, uv.y + uv.h}});
    vertices.push_back({{area.x, area.y + area.h}, color, {uv.x, uv.y + uv.h}});
    for (const int i : {0, 1, 2, 0, 2, 3}) {
        indices.push_back(first + i);
    }
}

void ProfilerOverlay::loadFont(TextRenderer& text, float size) {
    if (m_font.size == size) {
        return;
    }
    m_font = {};
    m_font.size = size;
    TextStyle style;
    style.size = size;
    // Between two others, so that the space around a character counts.
    const float around = text.measure("nn", style).x;
    for (char c = kFirst; c <= kLast; ++c) {
        m_font.widths[static_cast<std::size_t>(c - kFirst)] =
            text.measure(std::string{'n', c, 'n'}, style).x - around;
        m_font.characters += c;
        m_font.characters += '\n';
    }
    m_font.characters.pop_back();
    m_font.space = text.measure("n n", style).x - around;
    m_font.line = text.measure("n\nn", style).y - text.measure("n", style).y;
    m_font.picture = text.measure(m_font.characters, style);
}

float ProfilerOverlay::widthOf(std::string_view text) const {
    float width = 0.0f;
    for (const char c : text) {
        width += c >= kFirst && c <= kLast ? m_font.widths[static_cast<std::size_t>(c - kFirst)]
                                           : m_font.space;
    }
    return width;
}

void ProfilerOverlay::put(std::string_view text, Vec2 at, Color color, bool right) {
    float x = std::round(right ? at.x - widthOf(text) : at.x);
    const float y = std::round(at.y);
    for (const char c : text) {
        if (c < kFirst || c > kLast) {
            x += m_font.space;
            continue;
        }
        const auto i = static_cast<std::size_t>(c - kFirst);
        const float width = std::ceil(m_font.widths[i]) + 1.0f;
        m_text.quad({x, y, width, m_font.line}, color,
                    {0.0f, static_cast<float>(i) * m_font.line / m_font.picture.y,
                     width / m_font.picture.x, m_font.line / m_font.picture.y});
        x += m_font.widths[i];
    }
}

float ProfilerOverlay::tableWidth(const std::vector<ProfileRow>& rows, int columns) const {
    float names = 12.0f * m_font.size;
    for (const ProfileRow& row : rows) {
        names = std::max(names, static_cast<float>(row.depth) * m_font.size + widthOf(row.name));
    }
    return names + static_cast<float>(columns) * 3.8f * m_font.size;
}

void ProfilerOverlay::putTable(std::string_view title, const std::vector<ProfileRow>& rows, Vec2 at,
                               float width, bool calls) {
    const float column = 3.8f * m_font.size;
    const float right = at.x + width;
    const float worst = calls ? right - column : right;
    const float ms = worst - column;
    put(title, at, kDim);
    put("ms", {ms, at.y}, kDim, true);
    put("worst", {worst, at.y}, kDim, true);
    if (calls) {
        put("calls", {right, at.y}, kDim, true);
    }
    const std::size_t hot = costliest(rows);
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const ProfileRow& row = rows[i];
        at.y += m_font.line;
        const Color color = i == hot ? kSlow : row.wait ? kDim : kText;
        put(row.name, {at.x + static_cast<float>(row.depth) * m_font.size, at.y}, color);
        put(std::format("{:.2f}", row.ms), {ms, at.y}, color, true);
        put(std::format("{:.2f}", row.worst), {worst, at.y}, kDim, true);
        if (calls) {
            put(std::format("{:.1f}", row.calls), {right, at.y}, kDim, true);
        }
    }
}

void ProfilerOverlay::refresh(const Profiler& profiler, Vec2 screen, TextRenderer& text, float top,
                              bool hasGpu, const Renderer3D* scene) {
    ProfileReport report = profiler.report();
    for (auto* rows : {&report.cpu, &report.gpu}) {
        std::erase_if(*rows, [](const ProfileRow& row) { return row.worst < kSmallest; });
    }
    std::string summary = "Measuring...";
    if (report.frames > 0) {
        summary = std::format("{:.0f} fps    frame {:.1f} ms (worst {:.1f})    CPU {:.1f} ms",
                              report.frameMs > 0.0 ? 1000.0 / report.frameMs : 0.0, report.frameMs,
                              report.worstFrameMs, report.cpuMs);
        if (!report.gpu.empty()) {
            summary += std::format("    GPU {:.1f} ms", report.gpuMs);
        } else if (!hasGpu) {
            summary += "    GPU not measured";
        }
    }
    if (scene != nullptr) {
        const Vec2 size = scene->sceneSize();
        summary += std::format("    3D {:.0f}x{:.0f} {}", size.x, size.y, scene->backendName());
    }

    // Larger on large screens, and smaller if the longer table would not fit.
    // In steps of 2, because rows come and go and every size needs its picture.
    const auto lines = static_cast<float>(std::max(report.cpu.size(), report.gpu.size()) + 2);
    const float room = (screen.y - top - 3.0f * kMargin) / (lines * 1.3f + 4.0f);
    const float size = std::min(std::clamp(screen.y / 60.0f, 12.0f, 22.0f), room);
    loadFont(text, std::max(2.0f * std::floor(size / 2.0f), 8.0f));

    m_text.vertices.clear();
    m_text.indices.clear();
    const float gap = 2.0f * m_font.size;
    const float cpuWidth = report.cpu.empty() ? 0.0f : tableWidth(report.cpu, 3);
    const float gpuWidth = report.gpu.empty() ? 0.0f : tableWidth(report.gpu, 2);
    const float width =
        std::max(widthOf(summary), cpuWidth + (gpuWidth > 0.0f ? gap + gpuWidth : 0.0f));
    Vec2 at{2.0f * kMargin, top + 0.5f * kMargin};
    put(summary, at, kText);
    at.y += m_font.line + 0.4f * m_font.size;
    m_graphArea = {at.x, at.y, width, 3.5f * m_font.size};
    at.y += m_graphArea.h + 0.4f * m_font.size;
    if (!report.cpu.empty()) {
        putTable("CPU", report.cpu, at, cpuWidth, true);
    }
    if (!report.gpu.empty()) {
        putTable("GPU", report.gpu, {at.x + cpuWidth + gap, at.y}, gpuWidth, false);
    }
    const float bottom = at.y + (lines - 1.0f) * m_font.line;
    m_panel = {kMargin, top, width + 2.0f * kMargin, bottom + 0.5f * kMargin - top};
}

void ProfilerOverlay::drawGraph(const Profiler& profiler, Renderer2D& renderer) {
    const std::vector<Profiler::FrameTime> frames = profiler.history();
    constexpr float kSmooth = 1000.0f / 60.0f;
    // High enough for 30 fps, or for the slowest frame shown.
    float top = 2.0f * kSmooth;
    for (const auto& frame : frames) {
        top = std::max(top, frame.ms);
    }
    m_graph.vertices.clear();
    m_graph.indices.clear();
    const Rect area = m_graphArea;
    const auto heightOf = [&](float ms) { return area.y + area.h * (1.0f - ms / top); };
    const float step = area.w / static_cast<float>(Profiler::kHistory);
    float x = area.x + area.w - step * static_cast<float>(frames.size());
    for (const auto& frame : frames) {
        const float work = std::max(frame.ms - frame.wait, 0.0f);
        const float middle = heightOf(work);
        m_graph.quad({x, middle, step, area.y + area.h - middle}, work > kSmooth ? kSlow : kWork);
        m_graph.quad({x, heightOf(frame.ms), step, middle - heightOf(frame.ms)}, kWait);
        x += step;
    }
    m_graph.quad({area.x, std::round(heightOf(kSmooth)), area.w, 1.0f}, kText); // 60 fps
    renderer.drawScreenGeometry(nullptr, m_graph.vertices, m_graph.indices, {}, std::nullopt,
                                kLayer);
}

void ProfilerOverlay::draw(const Profiler& profiler, TextRenderer& text, float top, bool hasGpu,
                           const Renderer3D* scene) {
    Renderer2D& renderer = text.renderer();
    const Vec2 screen = renderer.outputSize();
    const auto now = std::chrono::steady_clock::now();
    if (!m_ready || screen.x != m_screen.x || screen.y != m_screen.y ||
        std::chrono::duration<double>(now - m_refreshed).count() >= kRefreshSeconds) {
        // Until there is something to show, look again every frame.
        m_ready = !profiler.history().empty();
        m_refreshed = now;
        m_screen = screen;
        refresh(profiler, screen, text, top, hasGpu, scene);
    }
    renderer.drawScreenRect(m_panel, kPanel, kLayer);
    drawGraph(profiler, renderer);
    TextStyle style;
    style.size = m_font.size;
    // Asked for every frame, which keeps it in the text renderer's cache.
    const Texture* picture = text.rasterize(m_font.characters, style);
    renderer.drawScreenGeometry(picture, m_text.vertices, m_text.indices, {}, std::nullopt, kLayer);
}

} // namespace splitter
