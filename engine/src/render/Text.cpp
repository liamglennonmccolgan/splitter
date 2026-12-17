#include "splitter/render/Text.hpp"

#include "splitter/assets/AssetManager.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/render/Renderer2D.hpp"
#include "splitter/render/Texture.hpp"

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <span>
#include <unordered_map>

namespace splitter {

namespace embedded {
std::span<const unsigned char> defaultFont(); // generated from engine/assets/fonts
}

TextAlign parseTextAlign(std::string_view name) {
    if (name == "center" || name == "centre") {
        return TextAlign::Center;
    }
    if (name == "right") {
        return TextAlign::Right;
    }
    return TextAlign::Left;
}

namespace {

/// Font sizes are whole pixels, so nearby sizes share one rasterization.
int pixelSize(float size) {
    return std::clamp(static_cast<int>(std::lround(size)), 1, 1024);
}

TTF_HorizontalAlignment ttfAlign(TextAlign align) {
    switch (align) {
    case TextAlign::Center:
        return TTF_HORIZONTAL_ALIGN_CENTER;
    case TextAlign::Right:
        return TTF_HORIZONTAL_ALIGN_RIGHT;
    case TextAlign::Left:
        break;
    }
    return TTF_HORIZONTAL_ALIGN_LEFT;
}

/// One font file and the sizes opened from it. The bytes must outlive the fonts.
struct FontFile {
    std::string bytes; // empty for the built-in font, whose bytes are static
    std::span<const unsigned char> data;
    bool failed = false;
    std::map<int, TTF_Font*> sizes;
    AssetManager::WatchId watch = 0;

    void closeAll() {
        for (auto& [size, font] : sizes) {
            TTF_CloseFont(font);
        }
        sizes.clear();
    }
};

struct CachedText {
    Texture texture;
    std::uint64_t lastUsed = 0;
};

} // namespace

struct TextRenderer::Impl {
    AssetManager& assets;
    Renderer2D& renderer;
    bool ready = false;
    std::unordered_map<std::string, FontFile> fonts;
    std::unordered_map<std::string, CachedText> cache;
    std::uint64_t frame = 1;

    Impl(AssetManager& a, Renderer2D& r) : assets(a), renderer(r) {
        ready = TTF_Init();
        if (!ready) {
            log::error("Text disabled: TTF_Init failed: {}", SDL_GetError());
        }
    }

    ~Impl() {
        cache.clear();
        for (auto& [path, file] : fonts) {
            file.closeAll();
            if (file.watch != 0) {
                assets.unwatch(file.watch);
            }
        }
        if (ready) {
            TTF_Quit();
        }
    }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    FontFile& file(const std::string& path) {
        if (const auto it = fonts.find(path); it != fonts.end()) {
            return it->second;
        }
        FontFile& f = fonts[path];
        if (path.empty()) {
            f.data = embedded::defaultFont();
            return f;
        }
        load(path, f);
        f.watch = assets.watch(path, [this, path] { reload(path); });
        return f;
    }

    void load(const std::string& path, FontFile& f) {
        auto bytes = assets.readText(path);
        f.failed = !bytes.has_value();
        f.bytes = bytes ? std::move(*bytes) : std::string();
        f.data = {reinterpret_cast<const unsigned char*>(f.bytes.data()), f.bytes.size()};
    }

    void reload(const std::string& path) {
        const auto it = fonts.find(path);
        if (it == fonts.end()) {
            return;
        }
        // Anything drawn with the old font is stale; drop the whole cache.
        cache.clear();
        it->second.closeAll();
        load(path, it->second);
        log::info("Reloaded font '{}'", path);
    }

    TTF_Font* font(const std::string& path, int size) {
        if (!ready) {
            return nullptr;
        }
        FontFile& f = file(path);
        if (f.failed || f.data.empty()) {
            return nullptr;
        }
        if (const auto it = f.sizes.find(size); it != f.sizes.end()) {
            return it->second;
        }
        SDL_IOStream* io = SDL_IOFromConstMem(f.data.data(), f.data.size());
        TTF_Font* opened =
            io != nullptr ? TTF_OpenFontIO(io, true, static_cast<float>(size)) : nullptr;
        if (opened == nullptr) {
            log::error("Cannot open font '{}': {}", path.empty() ? "(built-in)" : path,
                       SDL_GetError());
            f.failed = true;
            return nullptr;
        }
        f.sizes.emplace(size, opened);
        return opened;
    }

    static std::string key(std::string_view text, const TextStyle& style, int size, int wrap) {
        std::string k = style.font;
        k += '\x1f';
        k += std::to_string(size);
        k += '\x1f';
        k += std::to_string(wrap);
        k += '\x1f';
        k += std::to_string(static_cast<int>(style.align));
        k += '\x1f';
        k += text;
        return k;
    }

    const Texture* rasterize(std::string_view text, const TextStyle& style) {
        if (text.empty()) {
            return nullptr;
        }
        const int size = pixelSize(style.size);
        const int wrap = std::max(0, static_cast<int>(std::lround(style.wrapWidth)));
        const std::string k = key(text, style, size, wrap);
        if (const auto it = cache.find(k); it != cache.end()) {
            it->second.lastUsed = frame;
            return &it->second.texture;
        }
        TTF_Font* f = font(style.font, size);
        if (f == nullptr) {
            return nullptr;
        }
        TTF_SetFontWrapAlignment(f, ttfAlign(style.align));

        Texture texture;
        if (SDL_Renderer* sdl = renderer.sdlRenderer(); sdl != nullptr) {
            // White text, tinted by the draw colour, so colour changes are free.
            const SDL_Color white{255, 255, 255, 255};
            // A wrap width of 0 still breaks lines at '\n'.
            SDL_Surface* surface =
                TTF_RenderText_Blended_Wrapped(f, text.data(), text.size(), white, wrap);
            if (surface == nullptr) {
                log::warn("Cannot draw text: {}", SDL_GetError());
                return nullptr;
            }
            SDL_Texture* gpu = SDL_CreateTextureFromSurface(sdl, surface);
            const int w = surface->w;
            const int h = surface->h;
            SDL_DestroySurface(surface);
            if (gpu == nullptr) {
                log::warn("Cannot upload text: {}", SDL_GetError());
                return nullptr;
            }
            SDL_SetTextureScaleMode(gpu, SDL_SCALEMODE_LINEAR);
            texture = Texture(w, h, gpu);
        } else {
            // Headless: measure exactly, make no GPU texture.
            int w = 0;
            int h = 0;
            if (!TTF_GetStringSizeWrapped(f, text.data(), text.size(), wrap, &w, &h)) {
                return nullptr;
            }
            texture = Texture(w, h, nullptr);
        }
        auto [it, inserted] = cache.emplace(k, CachedText{std::move(texture), frame});
        return &it->second.texture;
    }
};

TextRenderer::TextRenderer(AssetManager& assets, Renderer2D& renderer)
    : m_impl(std::make_unique<Impl>(assets, renderer)) {}

TextRenderer::~TextRenderer() = default;

Vec2 TextRenderer::measure(std::string_view text, const TextStyle& style) {
    const Texture* t = m_impl->rasterize(text, style);
    if (t == nullptr) {
        return {};
    }
    return {static_cast<float>(t->width()), static_cast<float>(t->height())};
}

const Texture* TextRenderer::rasterize(std::string_view text, const TextStyle& style) {
    return m_impl->rasterize(text, style);
}

void TextRenderer::drawScreen(std::string_view text, Vec2 position, Vec2 pivot,
                              const TextStyle& style, int layer) {
    const Texture* t = m_impl->rasterize(text, style);
    if (t == nullptr) {
        return;
    }
    const auto w = static_cast<float>(t->width());
    const auto h = static_cast<float>(t->height());
    // Whole pixels keep glyph edges crisp.
    const Rect dest{std::round(position.x - pivot.x * w), std::round(position.y - pivot.y * h), w,
                    h};
    m_impl->renderer.drawScreenImage(t, Rect{0.0f, 0.0f, w, h}, dest, style.color, layer);
}

void TextRenderer::drawWorld(std::string_view text, Vec2 position, Vec2 pivot, float worldSize,
                             float wrapWidthWorld, const TextStyle& style, float rotation,
                             int layer) {
    const float ppu = m_impl->renderer.pixelsPerUnit();
    if (!(ppu > 0.0f)) {
        return;
    }
    TextStyle pixels = style;
    pixels.size = worldSize * ppu;
    pixels.wrapWidth = wrapWidthWorld * ppu;
    if (pixels.size < 1.0f) {
        return; // too small to read at this zoom
    }
    const Texture* t = m_impl->rasterize(text, pixels);
    if (t == nullptr) {
        return;
    }
    const auto w = static_cast<float>(t->width());
    const auto h = static_cast<float>(t->height());
    m_impl->renderer.drawQuad(t, Rect{0.0f, 0.0f, w, h}, position, Vec2{w / ppu, h / ppu}, pivot,
                              rotation, style.color, false, layer);
}

void TextRenderer::endFrame() {
    const std::uint64_t frame = m_impl->frame;
    std::erase_if(m_impl->cache, [frame](const auto& entry) {
        return entry.second.lastUsed + 1 < frame; // keep what was used this frame or last
    });
    ++m_impl->frame;
}

Renderer2D& TextRenderer::renderer() {
    return m_impl->renderer;
}

std::size_t TextRenderer::cachedCount() const {
    return m_impl->cache.size();
}

} // namespace splitter
