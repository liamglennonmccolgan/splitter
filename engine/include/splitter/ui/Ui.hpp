#pragma once

#include "splitter/core/Math.hpp"
#include "splitter/ecs/Entity.hpp"

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

union SDL_Event;

namespace splitter {

class AssetManager;
class ComponentRegistry;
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
    /// Events since the last call, oldest first.
    std::vector<UiEvent> takeEvents();

    /// Element access, by the document's entity and the element's id.
    /// Each returns false if the document or element does not exist.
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

    /// Serves `content` for `path` instead of a file in the assets folder, for
    /// documents the engine generates (the credits screen). Documents using the
    /// path reload when it is replaced.
    void setBuiltinFile(std::string path, std::string content);
    /// Shows or hides a document that belongs to no entity or scene, so it
    /// survives scene changes and is never saved (the credits screen). It is
    /// opened the first time and drawn above the scene's documents. Returns the
    /// handle that the element functions take and UiEvents carry; it is not an
    /// entity of any world.
    Entity showOverlay(std::string_view path, bool visible = true);
    /// True if the overlay with this path is open and visible.
    [[nodiscard]] bool overlayVisible(std::string_view path) const;

    /// Number of loaded documents.
    [[nodiscard]] std::size_t documentCount() const;
    /// True while the pointer is over a visible document element.
    [[nodiscard]] bool pointerOverUi() const;

    struct Impl;

private:
    std::unique_ptr<Impl> m_impl;
};

} // namespace splitter
