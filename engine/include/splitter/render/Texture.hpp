#pragma once

struct SDL_Texture;

namespace splitter {

/// A 2D image ready to draw. In headless runs `gpu` is null but the size is
/// still known, so layout and tests behave the same as with a window.
/// Move-only: it owns its GPU texture.
class Texture {
public:
    Texture() = default;
    Texture(int width, int height, SDL_Texture* gpu)
        : m_width(width), m_height(height), m_gpu(gpu) {}
    ~Texture();
    Texture(Texture&& other) noexcept;
    Texture& operator=(Texture&& other) noexcept;
    Texture(const Texture&) = delete;
    Texture& operator=(const Texture&) = delete;

    [[nodiscard]] int width() const { return m_width; }
    [[nodiscard]] int height() const { return m_height; }
    [[nodiscard]] SDL_Texture* gpu() const { return m_gpu; }

private:
    int m_width = 0;
    int m_height = 0;
    SDL_Texture* m_gpu = nullptr;
};

} // namespace splitter
