#pragma once
// Private: state shared by the editor's panels. Each panel is a free function
// in its own file that draws one ImGui window from this context.

#include "splitter/core/Log.hpp"
#include "splitter/ecs/Reflection.hpp"
#include "splitter/editor/EditorCamera.hpp"
#include "splitter/editor/EditorState.hpp"
#include "splitter/editor/Picking.hpp"

#include <imgui.h>

#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace splitter {

class Game;

namespace editor {

/// Drag-and-drop payload type for asset paths (a NUL-terminated string).
inline constexpr const char* kAssetPayload = "SPLITTER_ASSET";

enum class GizmoOp { Move, Rotate, Scale };

/// Log lines for the Console panel. Filled from any thread.
class ConsoleBuffer {
public:
    struct Line {
        log::Level level;
        std::string text;
    };
    void add(log::Level level, std::string_view text);
    void clear();
    /// A copy of the lines, oldest first.
    [[nodiscard]] std::vector<Line> lines() const;
    [[nodiscard]] std::size_t errorCount() const;

private:
    static constexpr std::size_t kMaxLines = 2000;
    mutable std::mutex m_mutex;
    std::deque<Line> m_lines;
    std::size_t m_errors = 0;
};

/// A file or folder under the game's asset root, as the Assets panel lists it.
struct AssetEntry {
    std::string path; ///< asset path, forward slashes ("textures/hero.png")
    std::string name; ///< last path part
    bool folder = false;
    std::vector<AssetEntry> children;
};

/// An action waiting for "Save / Discard / Cancel" because the scene has unsaved changes.
struct PendingAction {
    enum class Kind { Open, Quit } kind = Kind::Open;
    std::string path;
};

struct Context {
    Game* game = nullptr;
    std::optional<EditorState> state;
    ConsoleBuffer console;
    bool headless = true;

    // Scene view
    EditorCamera2D camera2D;
    EditorCamera3D camera3D;
    /// The scene view's content rectangle in ImGui coordinates (points).
    ImVec2 viewPos{0.0f, 0.0f};
    ImVec2 viewSize{1.0f, 1.0f};
    /// ImGui points to window pixels (HiDPI).
    ImVec2 pixelScale{1.0f, 1.0f};
    bool sceneHovered = false;
    bool sceneFocused = false;
    /// In play mode the scene view shows the game's own camera unless this is on.
    bool editorCameraInPlay = false;
    bool showGrid = true;
    GizmoOp gizmo = GizmoOp::Move;
    bool gizmoLocal = false;
    bool snap = false;
    float snapMove = 0.5f;
    float snapAngle = 15.0f;
    float snapScale = 0.1f;
    bool gizmoActive = false;

    // Panels
    bool showHierarchy = true;
    bool showInspector = true;
    bool showAssets = true;
    bool showConsole = true;
    bool showDemo = false;
    std::string hierarchyFilter;
    std::string assetFilter;
    std::string componentFilter;
    /// The selected entity's Prefab path before the field being typed in
    /// changed it, so finishing the edit can swap the prefab's children.
    Entity prefabEntity = kNullEntity;
    std::string prefabPath;
    AssetEntry assets;
    double assetRescanTimer = 0.0;
    std::string selectedAsset;
    bool resetLayout = true;

    // Popups
    std::optional<PendingAction> pending;
    bool openSaveAs = false;
    bool openNewScene = false;
    std::string pathInput;
    std::string fileError;

    [[nodiscard]] EditorState& editor() { return *state; }
    [[nodiscard]] bool is3D() const;
    /// The scene view's size in pixels (what the renderers draw into).
    [[nodiscard]] Vec2 viewportPixels() const;
    /// Mouse position in scene-view pixels.
    [[nodiscard]] Vec2 mousePixels() const;
    /// Scene-view pixels to ImGui screen coordinates, and back.
    [[nodiscard]] ImVec2 toScreen(Vec2 pixels) const;
    /// Size of picking markers (cameras, lights, empty entities) in world units.
    [[nodiscard]] float markerSize() const;
    [[nodiscard]] ModelBounds modelBounds() const;

    /// Opens a scene, asking first if there are unsaved changes.
    void requestOpen(const std::string& path);
    void saveOrAsk();
    void rescanAssets();
    /// Centers the editor camera on the selection.
    void frameSelected();
};

// Panels, one per file.
void drawMenuBar(Context& ctx);
void drawScenePanel(Context& ctx);
void drawHierarchyPanel(Context& ctx);
void drawInspectorPanel(Context& ctx);
void drawAssetsPanel(Context& ctx);
void drawConsolePanel(Context& ctx);
void drawPopups(Context& ctx);
void handleShortcuts(Context& ctx);

/// Whether an asset is a scene file (a JSON document with an "entities"
/// list). Other JSON assets are entities: prefabs.
bool isSceneFile(Context& ctx, const std::string& path);

/// Editors for one reflected field. Returns true while the value changes;
/// sets `committed` when an edit finishes (the moment to record undo).
bool drawField(const FieldInfo& field, void* component, bool& committed);

} // namespace editor
} // namespace splitter
