#pragma once

#include "splitter/render/Image.hpp"

#include <memory>
#include <utility>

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
    /// A compressed texture: `gpu` only refers to `storage`, which holds the
    /// texels and is released after it.
    Texture(int width, int height, SDL_Texture* gpu, TextureFormat format,
            std::shared_ptr<void> storage)
        : m_width(width), m_height(height), m_gpu(gpu), m_format(format),
          m_storage(std::move(storage)) {}
    ~Texture();
    Texture(Texture&& other) noexcept;
    Texture& operator=(Texture&& other) noexcept;
    Texture(const Texture&) = delete;
    Texture& operator=(const Texture&) = delete;

    [[nodiscard]] int width() const { return m_width; }
    [[nodiscard]] int height() const { return m_height; }
    [[nodiscard]] SDL_Texture* gpu() const { return m_gpu; }
    [[nodiscard]] TextureFormat format() const { return m_format; }

private:
    int m_width = 0;
    int m_height = 0;
    SDL_Texture* m_gpu = nullptr;
    TextureFormat m_format = TextureFormat::Rgba8;
    std::shared_ptr<void> m_storage;
};

} // namespace splitter
