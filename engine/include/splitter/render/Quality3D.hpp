#pragma once

#include <optional>
#include <string_view>

namespace splitter {

/// How much work the GPU may put into 3D pictures. Scenes ask for a look (PostProcess, light
/// shadows, liquids), and this caps it, so that one scene suits a desktop and a phone. The
/// software backend, which is plain enough already, ignores it.
struct Quality3D {
    /// The most lines (pixels along the shorter side of the screen) that 3D is drawn with, or 0
    /// for as many as the screen has. The picture is then stretched over the screen. 2D, text,
    /// and interfaces always have every pixel.
    int lines = 0;
    /// Below `lines`, the resolution follows the frame rate: down to this many lines when the GPU
    /// cannot keep up with `targetFps`, and back up when it can. 0 keeps it at `lines`.
    int minLines = 0;
    float targetFps = 60.0f;
    /// The most samples per pixel; PostProcess.msaa may ask for fewer.
    int msaa = 8;
    bool ambientOcclusion = true;
    /// Particles fade into what they touch. Reading what is behind them interrupts the scene's
    /// render pass, which costs phones a round trip of the whole picture to memory.
    bool softParticles = true;
    /// Pixels along the side of the sun's shadow map, and of each point or spot light view.
    int sunShadowSize = 2048;
    int lightShadowSize = 512;
    /// Nine lookups per shadow rather than four, for softer edges.
    bool smoothShadows = true;
    /// Liquids mirror the scene, are lit through their depth, and have fine ripples. Without
    /// this they mirror only the sky.
    bool detailedLiquids = true;
    /// The share (0 to 1) of foliage that is drawn, where it is only for show: what has a
    /// Collider is always all there.
    float foliage = 1.0f;
    /// The share (0 to 1) of the particles of effects that run on the GPU, which are the ones
    /// with many thousands (rain, snow).
    float gpuParticles = 1.0f;
    /// Lights the scene in 32 bits per pixel rather than 64, where the GPU can. Halves the memory
    /// traffic, and may show faint bands in smooth gradients. Read when the renderer starts.
    bool compactColor = false;

    /// "high" (all that scenes ask for; the default on computers), "medium", or "low" (the
    /// default on phones). nullopt for anything else.
    [[nodiscard]] static std::optional<Quality3D> preset(std::string_view name);

    friend bool operator==(const Quality3D&, const Quality3D&) = default;
};

/// Chooses how many lines to draw 3D with, from how long frames take. Frame times alone say
/// whether the GPU keeps up, but not by how much, because frames wait for the screen. So this
/// tries a higher resolution now and then, and waits longer before the next try if that fails.
class ResolutionGovernor {
public:
    /// Starts over at `most` lines. With `least` of 0 or `most`, it stays there.
    void reset(int least, int most, double targetSeconds);
    /// Notes a frame: how long it took, and how much of that the CPU spent waiting for the GPU or
    /// the screen. Returns true if lines() changed.
    bool frame(double seconds, double waited);
    [[nodiscard]] int lines() const { return m_lines; }

private:
    void set(int lines);

    int m_least = 0;
    int m_most = 0;
    int m_lines = 0;
    double m_target = 1.0 / 60.0;
    /// Since the last look at the average.
    double m_seconds = 0.0;
    double m_waited = 0.0;
    int m_frames = 0;
    int m_slow = 0;      ///< averages in a row that were too slow
    double m_skip = 0.0; ///< seconds to leave out, while a change settles
    double m_good = 0.0; ///< seconds since the last change or slow average
    double m_patience = 0.0;
    bool m_hitched = false;
    int m_before = 0; ///< the lines before a try that is not settled yet, or 0
};

} // namespace splitter
