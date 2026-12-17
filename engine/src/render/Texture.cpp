#include "splitter/render/Texture.hpp"

#include <SDL3/SDL.h>

#include <utility>

namespace splitter {

Texture::~Texture() {
    if (m_gpu != nullptr) {
        SDL_DestroyTexture(m_gpu);
    }
}

Texture::Texture(Texture&& other) noexcept
    : m_width(other.m_width), m_height(other.m_height), m_gpu(std::exchange(other.m_gpu, nullptr)) {
}

Texture& Texture::operator=(Texture&& other) noexcept {
    if (this != &other) {
        if (m_gpu != nullptr) {
            SDL_DestroyTexture(m_gpu);
        }
        m_width = other.m_width;
        m_height = other.m_height;
        m_gpu = std::exchange(other.m_gpu, nullptr);
    }
    return *this;
}

} // namespace splitter
