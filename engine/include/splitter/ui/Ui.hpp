#pragma once

#include "splitter/core/Math.hpp"
#include "splitter/ecs/Entity.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

union SDL_Event;

namespace splitter {

class AssetManager;
class ComponentRegistry;
class Localization;
class Renderer2D;
class World;

/// A UI document (menus, HUDs, dialogue, inventories) shown while the entity
/// exists. Documents are RML files (HTML-like markup) styled with RCSS (CSS
/// with a few differences), drawn by RmlUi. See docs/ARCHITECTURE.md, "Game UI".
struct UiDocument {
    /// Asset path of the .rml file, e.g. "ui/hud.rml".
    std::string path;
    bool visible = true;
};

void registerUiComponents(ComponentRegistry& registry);

/// Something a player did in a document: a click, a changed form field, a
/// submitted form. `id` is the id of the element that was used (or of its
/// closest ancestor that has one), `value` the field's value, if any.
struct UiEvent {
    Entity entity;
    std::string type;
    std::string id;
    std::string value;
};

/// Loads, lays out, draws, and routes input to the UiDocument components of a
/// world. One UiSystem may exist at a time (RmlUi is global).
///
/// The `dp` unit of style sheets is an interface pixel (see Game::uiScale): measure in it, and
/// documents are the right size on phones too. `px` is a pixel of the screen.
///
/// Documents hot-reload when their RML file or any style sheet, template, or
/// font they loaded changes. Headless runs lay documents out and record their
/// draw commands like any other 2D drawing.
class UiSystem {
public:
    UiSystem(AssetManager& assets, Renderer2D& renderer);
    ~UiSystem();
    UiSystem(const UiSystem&) = delete;
    UiSystem& operator=(const UiSystem&) = delete;

    /// False if RmlUi could not start (or another UiSystem is alive).
    [[nodiscard]] bool ready() const;

    /// Translates documents, now and whenever the language changes. An element with a `loc`
    /// attribute shows the text with that key, `<button loc="menu.quit">Quit</button>`, and
    /// `loc-<name>` fills in another attribute, `<input loc-placeholder="chat.hint"/>`. What the
    /// markup says itself stays where there is no text for the key. `localization` must outlive
    /// this, or be replaced by nullptr.
    void setLocalization(const Localization* localization);

    /// Opens, closes, shows, and hides documents to match the world's
    /// UiDocument components. Call once per frame, before update().
    void sync(World& world);
    /// Lays documents out for the current output size and runs animations.
    void update();
    /// Draws visible documents through the renderer at `layer` (above the HUD).
    void render(int layer = 2000);

    /// Feeds an input event to the UI. Returns true if the UI used it (the
    /// pointer is over a document element, or a text field has focus), in
    /// which case the game should ignore it.
    bool processEvent(const SDL_Event& event);
    /// Whether a visible element that takes input is under this point, in pixels.
    [[nodiscard]] bool covers(Vec2 pixel) const;
    /// A finger on the UI, in pixels: it clicks, drags sliders, and scrolls. Follow one at a time.
    enum class Touch : std::uint8_t { Down, Move, Up, Cancel };
    void touch(Touch phase, std::uint64_t finger, Vec2 pixel);
    /// Forgets images and glyphs, for when the graphics device has lost its textures.
    void releaseTextures();
    /// Events since the last call, oldest first.
    std::vector<UiEvent> takeEvents();

    /// Element access, by the document's entity and the element's id.
    /// Each returns false if the document or element does not exist.
    /// Setting an element's text or markup ends its translation by a `loc` attribute.
    bool setText(Entity document, std::string_view id, std::string_view text);
    bool setRml(Entity document, std::string_view id, std::string_view rml);
    bool setClass(Entity document, std::string_view id, std::string_view name, bool on);
    bool setStyle(Entity document, std::string_view id, std::string_view property,
                  std::string_view value);
    bool setAttribute(Entity document, std::string_view id, std::string_view name,
                      std::string_view value);
    bool setValue(Entity document, std::string_view id, std::string_view value);
    /// A form field's value, or nullopt.
    [[nodiscard]] std::optional<std::string> value(Entity document, std::string_view id) const;
    /// An element's inner RML (its markup), or nullopt.
    [[nodiscard]] std::optional<std::string> rml(Entity document, std::string_view id) const;
    /// Simulates a click on an element, as if the player clicked it (tests, gamepads).
    bool click(Entity document, std::string_view id);

    /// Number of loaded documents.
    [[nodiscard]] std::size_t documentCount() const;
    /// True while the pointer is over a visible document element.
    [[nodiscard]] bool pointerOverUi() const;

    struct Impl;

private:
    std::unique_ptr<Impl> m_impl;
};

} // namespace splitter
