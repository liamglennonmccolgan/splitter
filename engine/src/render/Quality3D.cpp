#include "splitter/render/Quality3D.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace splitter {

std::optional<Quality3D> Quality3D::preset(std::string_view name) {
    Quality3D q;
    if (name == "high") {
        return q;
    }
    if (name == "medium") {
        q.lines = 1080;
        q.minLines = 720;
        q.msaa = 2;
        q.sunShadowSize = 1024;
        return q;
    }
    if (name == "low") {
        q.lines = 720;
        q.minLines = 432;
        q.msaa = 1;
        q.ambientOcclusion = false;
        q.softParticles = false;
        q.sunShadowSize = 1024;
        q.lightShadowSize = 256;
        q.smoothShadows = false;
        q.detailedLiquids = false;
        q.foliage = 0.6f;
        q.gpuParticles = 0.4f;
        q.compactColor = true;
        return q;
    }
    return std::nullopt;
}

namespace {

constexpr double kWindow = 0.5;        // seconds that are averaged
constexpr double kSettle = 0.25;       // after a change, whose own frame is slow
constexpr double kHitch = 0.25;        // a single frame this long is loading, not drawing
constexpr double kFirstPatience = 4.0; // before trying more lines
constexpr double kMostPatience = 120.0;
constexpr int kStep = 24; // lines come in multiples of this

} // namespace

void ResolutionGovernor::reset(int least, int most, double targetSeconds) {
    m_most = most;
    m_least = least > 0 ? std::min(least, most) : most;
    m_target = targetSeconds;
    m_patience = kFirstPatience;
    m_before = 0;
    set(most);
}

void ResolutionGovernor::set(int lines) {
    m_lines = lines;
    m_seconds = m_waited = m_good = 0.0;
    m_frames = m_slow = 0;
    m_skip = kSettle;
}

bool ResolutionGovernor::frame(double seconds, double waited) {
    // One very long frame is loading. Several in a row are a GPU that is far behind.
    const bool hitch = seconds > kHitch && !m_hitched;
    m_hitched = seconds > kHitch;
    if (m_least >= m_most || hitch) {
        return false;
    }
    if (m_skip > 0.0) {
        m_skip -= seconds;
        return false;
    }
    m_seconds += seconds;
    m_waited += waited;
    ++m_frames;
    if (m_seconds < kWindow) {
        return false;
    }
    const double average = m_seconds / m_frames;
    const double idle = m_waited / m_seconds;
    const double window = m_seconds;
    m_seconds = m_waited = 0.0;
    m_frames = 0;

    if (average > 1.1 * m_target) {
        m_good = 0.0;
        // A CPU that hardly waits is what is slow, and fewer pixels would not help it.
        if (idle < 0.2) {
            m_slow = 0;
            return false;
        }
        if (m_before != 0) { // the last try was too much
            m_patience = std::min(2.0 * m_patience, kMostPatience);
            set(std::exchange(m_before, 0));
            return true;
        }
        // One slow moment is not worth a change, unless it is very slow.
        if (++m_slow < 2 && average < 1.5 * m_target) {
            return false;
        }
        if (m_lines <= m_least) {
            return false;
        }
        const double share = std::clamp(std::sqrt(0.95 * m_target / average), 0.7, 0.95);
        set(std::max(static_cast<int>(m_lines * share) / kStep * kStep, m_least));
        return true;
    }
    m_slow = 0;
    m_good += window;
    if (m_before != 0 && m_good >= 1.5) { // the last try holds
        m_before = 0;
        m_patience = kFirstPatience;
    }
    if (m_lines < m_most && m_good >= m_patience) {
        const int before = m_lines;
        set(std::min((m_lines + m_lines / 10) / kStep * kStep + kStep, m_most));
        m_before = before;
        return true;
    }
    return false;
}

} // namespace splitter
