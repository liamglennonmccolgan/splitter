#pragma once
// RmlUi's interfaces implemented over the engine: files come from the
// AssetManager, drawing goes through Renderer2D, and input comes from SDL.
// Private to the ui module.

#include "splitter/core/Math.hpp"

#include <RmlUi/Core/FileInterface.h>
#include <RmlUi/Core/Input.h>
#include <RmlUi/Core/RenderInterface.h>
#include <RmlUi/Core/SystemInterface.h>

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

union SDL_Event;

namespace splitter {

class AssetManager;
class Renderer2D;
class Texture;

/// Reads UI files (documents, style sheets, templates, fonts, images) from
/// the assets folder, and remembers which ones were read while recording,
/// so documents can hot-reload when any of them changes.
class UiFiles final : public Rml::FileInterface {
public:
    explicit UiFiles(AssetManager& assets) : m_assets(assets) {}

    Rml::FileHandle Open(const Rml::String& path) override;
    void Close(Rml::FileHandle file) override;
    size_t Read(void* buffer, size_t size, Rml::FileHandle file) override;
    bool Seek(Rml::FileHandle file, long offset, int origin) override;
    size_t Tell(Rml::FileHandle file) override;
    size_t Length(Rml::FileHandle file) override;

    /// Starts collecting the paths of files opened from now on.
    void beginRecording() {
        m_recorded.clear();
        m_recording = true;
    }
    std::vector<std::string> endRecording();

    /// Serves `content` for `path` instead of the assets folder (generated documents).
    void setBuiltin(std::string path, std::string content) {
        m_builtin[std::move(path)] = std::move(content);
    }

private:
    struct OpenFile {
        std::string data;
        std::size_t position = 0;
    };
    AssetManager& m_assets;
    std::map<Rml::FileHandle, OpenFile> m_open;
    Rml::FileHandle m_next = 1;
    bool m_recording = false;
    std::vector<std::string> m_recorded;
    std::map<std::string, std::string, std::less<>> m_builtin;
};

/// Clock, logging, clipboard, and on-screen keyboard for RmlUi.
class UiSystemInterface final : public Rml::SystemInterface {
public:
    double GetElapsedTime() override;
    bool LogMessage(Rml::Log::Type type, const Rml::String& message) override;
    void SetClipboardText(const Rml::String& text) override;
    void GetClipboardText(Rml::String& text) override;
    void ActivateKeyboard(Rml::Vector2f caretPosition, float lineHeight) override;
    void DeactivateKeyboard() override;

    Renderer2D* renderer = nullptr;
};

/// Turns RmlUi's meshes into Renderer2D geometry commands. RmlUi works in
/// premultiplied alpha; Renderer2D in straight alpha, so colours and
/// generated textures are converted on the way in.
class UiRenderInterface final : public Rml::RenderInterface {
public:
    Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex> vertices,
                                                Rml::Span<const int> indices) override;
    void RenderGeometry(Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation,
                        Rml::TextureHandle texture) override;
    void ReleaseGeometry(Rml::CompiledGeometryHandle geometry) override;
    Rml::TextureHandle LoadTexture(Rml::Vector2i& dimensions, const Rml::String& source) override;
    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> source,
                                       Rml::Vector2i dimensions) override;
    void ReleaseTexture(Rml::TextureHandle texture) override;
    void EnableScissorRegion(bool enable) override;
    void SetScissorRegion(Rml::Rectanglei region) override;

    Renderer2D* renderer = nullptr;
    AssetManager* assets = nullptr;
    int layer = 2000;

private:
    Rml::TextureHandle keep(Texture texture);

    bool m_scissorOn = false;
    Rect m_scissor;
};

/// SDL key code to RmlUi key, or KI_UNKNOWN.
Rml::Input::KeyIdentifier toRmlKey(std::uint32_t sdlKey);
/// RmlUi modifier flags for the keys held now.
int rmlModifiers();

} // namespace splitter
