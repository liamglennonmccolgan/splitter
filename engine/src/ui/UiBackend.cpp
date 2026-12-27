#include "ui/UiBackend.hpp"

#include "splitter/assets/AssetManager.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/render/Renderer2D.hpp"
#include "splitter/render/Texture.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace splitter {

// --- Files ---------------------------------------------------------------------------

Rml::FileHandle UiFiles::Open(const Rml::String& path) {
    auto data = m_assets.readText(path);
    if (!data) {
        return 0;
    }
    if (m_recording) {
        m_recorded.push_back(path);
    }
    const Rml::FileHandle handle = m_next++;
    m_open.emplace(handle, OpenFile{std::move(*data), 0});
    return handle;
}

void UiFiles::Close(Rml::FileHandle file) {
    m_open.erase(file);
}

size_t UiFiles::Read(void* buffer, size_t size, Rml::FileHandle file) {
    const auto it = m_open.find(file);
    if (it == m_open.end()) {
        return 0;
    }
    OpenFile& f = it->second;
    const std::size_t count = std::min(size, f.data.size() - f.position);
    std::memcpy(buffer, f.data.data() + f.position, count);
    f.position += count;
    return count;
}

bool UiFiles::Seek(Rml::FileHandle file, long offset, int origin) {
    const auto it = m_open.find(file);
    if (it == m_open.end()) {
        return false;
    }
    OpenFile& f = it->second;
    long base = 0;
    if (origin == SEEK_CUR) {
        base = static_cast<long>(f.position);
    } else if (origin == SEEK_END) {
        base = static_cast<long>(f.data.size());
    }
    const long target = base + offset;
    if (target < 0 || target > static_cast<long>(f.data.size())) {
        return false;
    }
    f.position = static_cast<std::size_t>(target);
    return true;
}

size_t UiFiles::Tell(Rml::FileHandle file) {
    const auto it = m_open.find(file);
    return it != m_open.end() ? it->second.position : 0;
}

size_t UiFiles::Length(Rml::FileHandle file) {
    const auto it = m_open.find(file);
    return it != m_open.end() ? it->second.data.size() : 0;
}

std::vector<std::string> UiFiles::endRecording() {
    m_recording = false;
    std::sort(m_recorded.begin(), m_recorded.end());
    m_recorded.erase(std::unique(m_recorded.begin(), m_recorded.end()), m_recorded.end());
    return std::move(m_recorded);
}

// --- System --------------------------------------------------------------------------

double UiSystemInterface::GetElapsedTime() {
    return static_cast<double>(SDL_GetTicksNS()) * 1e-9;
}

int UiSystemInterface::TranslateString(Rml::String& translated, const Rml::String& input) {
    const char* at = input.data();
    std::size_t left = input.size();
    while (left > 0 && !sawOtherLetters) {
        const Uint32 c = SDL_StepUTF8(&at, &left);
        // Inter covers Latin, Greek, Cyrillic, and most punctuation and symbols.
        sawOtherLetters = (c >= 0x0530 && c < 0x1E00) || c >= 0x2E80;
    }
    translated = input;
    return 0;
}

bool UiSystemInterface::LogMessage(Rml::Log::Type type, const Rml::String& message) {
    switch (type) {
    case Rml::Log::LT_ERROR:
    case Rml::Log::LT_ASSERT:
        log::error("UI: {}", message);
        break;
    case Rml::Log::LT_WARNING:
        log::warn("UI: {}", message);
        break;
    default:
        break; // info and debug chatter stays out of the log
    }
    return true;
}

void UiSystemInterface::SetClipboardText(const Rml::String& text) {
    SDL_SetClipboardText(text.c_str());
}

void UiSystemInterface::GetClipboardText(Rml::String& text) {
    char* clip = SDL_GetClipboardText();
    text = clip != nullptr ? clip : "";
    SDL_free(clip);
}

namespace {
SDL_Window* uiWindow(Renderer2D* renderer) {
    if (renderer == nullptr || renderer->sdlRenderer() == nullptr) {
        return nullptr;
    }
    return SDL_GetRenderWindow(renderer->sdlRenderer());
}
} // namespace

void UiSystemInterface::ActivateKeyboard(Rml::Vector2f caretPosition, float lineHeight) {
    if (SDL_Window* window = uiWindow(renderer)) {
        const SDL_Rect area{static_cast<int>(caretPosition.x), static_cast<int>(caretPosition.y), 1,
                            static_cast<int>(lineHeight)};
        SDL_SetTextInputArea(window, &area, 0);
        SDL_StartTextInput(window);
    }
}

void UiSystemInterface::DeactivateKeyboard() {
    if (SDL_Window* window = uiWindow(renderer)) {
        SDL_StopTextInput(window);
    }
}

// --- Rendering -----------------------------------------------------------------------

namespace {

Color straight(Rml::ColourbPremultiplied c) {
    if (c.alpha == 0) {
        return {0.0f, 0.0f, 0.0f, 0.0f};
    }
    const float a = static_cast<float>(c.alpha) / 255.0f;
    const auto channel = [a](Rml::byte v) {
        return std::min(1.0f, static_cast<float>(v) / 255.0f / a);
    };
    return {channel(c.red), channel(c.green), channel(c.blue), a};
}

} // namespace

Rml::CompiledGeometryHandle
UiRenderInterface::CompileGeometry(Rml::Span<const Rml::Vertex> vertices,
                                   Rml::Span<const int> indices) {
    auto* mesh = new Geometry2D;
    mesh->vertices.reserve(vertices.size());
    for (const Rml::Vertex& v : vertices) {
        mesh->vertices.push_back(Vertex2D{
            {v.position.x, v.position.y}, straight(v.colour), {v.tex_coord.x, v.tex_coord.y}});
    }
    mesh->indices.assign(indices.begin(), indices.end());
    return reinterpret_cast<Rml::CompiledGeometryHandle>(mesh);
}

void UiRenderInterface::RenderGeometry(Rml::CompiledGeometryHandle geometry,
                                       Rml::Vector2f translation, Rml::TextureHandle texture) {
    if (renderer == nullptr) {
        return;
    }
    const auto* mesh = reinterpret_cast<const Geometry2D*>(geometry);
    const auto* tex = reinterpret_cast<const Texture*>(texture);
    renderer->drawScreenGeometry(
        tex, mesh->vertices, mesh->indices, Vec2{translation.x, translation.y},
        m_scissorOn ? std::optional<Rect>(m_scissor) : std::nullopt, layer);
}

void UiRenderInterface::ReleaseGeometry(Rml::CompiledGeometryHandle geometry) {
    delete reinterpret_cast<Geometry2D*>(geometry);
}

Rml::TextureHandle UiRenderInterface::keep(Texture texture) {
    if (SDL_Texture* gpu = texture.gpu()) {
        SDL_SetTextureScaleMode(gpu, SDL_SCALEMODE_LINEAR);
    }
    return reinterpret_cast<Rml::TextureHandle>(new Texture(std::move(texture)));
}

Rml::TextureHandle UiRenderInterface::LoadTexture(Rml::Vector2i& dimensions,
                                                  const Rml::String& source) {
    if (renderer == nullptr || assets == nullptr) {
        return {};
    }
    const auto bytes = assets->readImage(source);
    if (!bytes) {
        log::error("UI: cannot read image '{}'", source);
        return {};
    }
    auto texture = renderer->loadTexture(*bytes);
    if (!texture) {
        log::error("UI: cannot decode image '{}'", source);
        return {};
    }
    dimensions = {texture->width(), texture->height()};
    return keep(std::move(*texture));
}

Rml::TextureHandle UiRenderInterface::GenerateTexture(Rml::Span<const Rml::byte> source,
                                                      Rml::Vector2i dimensions) {
    if (renderer == nullptr) {
        return {};
    }
    // Back to straight alpha, which is what Renderer2D blends with.
    std::vector<unsigned char> pixels(source.begin(), source.end());
    for (std::size_t i = 0; i + 3 < pixels.size(); i += 4) {
        const unsigned a = pixels[i + 3];
        if (a == 0 || a == 255) {
            continue;
        }
        for (std::size_t c = 0; c < 3; ++c) {
            pixels[i + c] = static_cast<unsigned char>(std::min(255u, pixels[i + c] * 255u / a));
        }
    }
    auto texture = renderer->createTexture(pixels.data(), dimensions.x, dimensions.y);
    if (!texture) {
        return {};
    }
    return keep(std::move(*texture));
}

void UiRenderInterface::ReleaseTexture(Rml::TextureHandle texture) {
    delete reinterpret_cast<Texture*>(texture);
}

void UiRenderInterface::EnableScissorRegion(bool enable) {
    m_scissorOn = enable;
}

void UiRenderInterface::SetScissorRegion(Rml::Rectanglei region) {
    m_scissor = {static_cast<float>(region.Left()), static_cast<float>(region.Top()),
                 static_cast<float>(region.Width()), static_cast<float>(region.Height())};
}

// --- Input ---------------------------------------------------------------------------

Rml::Input::KeyIdentifier toRmlKey(std::uint32_t sdlKey) {
    using namespace Rml::Input;
    if (sdlKey >= SDLK_A && sdlKey <= SDLK_Z) {
        return static_cast<KeyIdentifier>(KI_A + (sdlKey - SDLK_A));
    }
    if (sdlKey >= SDLK_0 && sdlKey <= SDLK_9) {
        return static_cast<KeyIdentifier>(KI_0 + (sdlKey - SDLK_0));
    }
    if (sdlKey >= SDLK_F1 && sdlKey <= SDLK_F12) {
        return static_cast<KeyIdentifier>(KI_F1 + (sdlKey - SDLK_F1));
    }
    switch (sdlKey) {
    case SDLK_SPACE:
        return KI_SPACE;
    case SDLK_RETURN:
        return KI_RETURN;
    case SDLK_KP_ENTER:
        return KI_NUMPADENTER;
    case SDLK_ESCAPE:
        return KI_ESCAPE;
    case SDLK_BACKSPACE:
        return KI_BACK;
    case SDLK_TAB:
        return KI_TAB;
    case SDLK_DELETE:
        return KI_DELETE;
    case SDLK_INSERT:
        return KI_INSERT;
    case SDLK_HOME:
        return KI_HOME;
    case SDLK_END:
        return KI_END;
    case SDLK_PAGEUP:
        return KI_PRIOR;
    case SDLK_PAGEDOWN:
        return KI_NEXT;
    case SDLK_LEFT:
        return KI_LEFT;
    case SDLK_RIGHT:
        return KI_RIGHT;
    case SDLK_UP:
        return KI_UP;
    case SDLK_DOWN:
        return KI_DOWN;
    case SDLK_MINUS:
        return KI_OEM_MINUS;
    case SDLK_PERIOD:
        return KI_OEM_PERIOD;
    case SDLK_COMMA:
        return KI_OEM_COMMA;
    case SDLK_LSHIFT:
        return KI_LSHIFT;
    case SDLK_RSHIFT:
        return KI_RSHIFT;
    case SDLK_LCTRL:
        return KI_LCONTROL;
    case SDLK_RCTRL:
        return KI_RCONTROL;
    default:
        return KI_UNKNOWN;
    }
}

int rmlModifiers() {
    const SDL_Keymod mods = SDL_GetModState();
    int result = 0;
    if ((mods & SDL_KMOD_CTRL) != 0) {
        result |= Rml::Input::KM_CTRL;
    }
    if ((mods & SDL_KMOD_SHIFT) != 0) {
        result |= Rml::Input::KM_SHIFT;
    }
    if ((mods & SDL_KMOD_ALT) != 0) {
        result |= Rml::Input::KM_ALT;
    }
    if ((mods & SDL_KMOD_GUI) != 0) {
        result |= Rml::Input::KM_META;
    }
    return result;
}

} // namespace splitter
