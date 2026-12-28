#pragma once
// Private: the profiler as drawn over a game.

#include "splitter/core/Math.hpp"
#include "splitter/core/Profiler.hpp"
#include "splitter/render/Renderer2D.hpp"

#include <array>
#include <chrono>
#include <string>
#include <string_view>
#include <vector>

namespace splitter {

class Renderer3D;
class TextRenderer;

class ProfilerOverlay {
public:
    /// Records the overlay into the text's renderer, above everything else.
    /// Starts `top` pixels from the top of the screen. `scene` is null in 2D games.
    void draw(const Profiler& profiler, TextRenderer& text, float top, bool hasGpu,
              const Renderer3D* scene);

private:
    static constexpr char kFirst = '!';
    static constexpr char kLast = '~';

    /// A size of the built-in font as one picture with a character per line.
    /// TextRenderer would make a new picture for every number that changes,
    /// which takes longer than most of what is measured.
    struct Font {
        float size = 0.0f;
        std::string characters;
        std::array<float, static_cast<std::size_t>(kLast - kFirst + 1)> widths{};
        float space = 0.0f;
        float line = 0.0f;
        Vec2 picture;
    };
    struct Mesh {
        std::vector<Vertex2D> vertices;
        std::vector<int> indices;
        void quad(Rect area, Color color, Rect uv = {});
    };

    void loadFont(TextRenderer& text, float size);
    [[nodiscard]] float widthOf(std::string_view text) const;
    /// `at` is the top left corner, or the top right one with `right`.
    void put(std::string_view text, Vec2 at, Color color, bool right = false);
    /// Lays the numbers out. They change twice a second, so that one can read them.
    void refresh(const Profiler& profiler, Vec2 screen, TextRenderer& text, float top, bool hasGpu,
                 const Renderer3D* scene);
    [[nodiscard]] float tableWidth(const std::vector<ProfileRow>& rows, int columns) const;
    void putTable(std::string_view title, const std::vector<ProfileRow>& rows, Vec2 at, float width,
                  bool calls);
    /// The last frames as bars, newest at the right.
    void drawGraph(const Profiler& profiler, Renderer2D& renderer);

    std::chrono::steady_clock::time_point m_refreshed;
    bool m_ready = false;
    Vec2 m_screen;
    Font m_font;
    Mesh m_text;
    Mesh m_graph;
    Rect m_panel;
    Rect m_graphArea;
};

} // namespace splitter
