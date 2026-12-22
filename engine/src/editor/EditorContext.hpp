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

/// What dragging in the scene view does instead of selecting (TerrainTool.cpp).
enum class BrushTool { None, Raise, Level, Smooth, Roughen, Paint, Holes, Scatter };

struct BrushState {
    BrushTool tool = BrushTool::None;
    float radius = 4.0f; ///< meters
    float hardness = 0.3f;
    /// Meters a second for Raise and Roughen, and how fast the others work.
    float strength = 4.0f;
    float bumpSize = 5.0f;
    std::string mask;
    /// The layer or foliage whose mask was last chosen by selecting it.
    Entity maskFrom;
    std::string newMask;
    float paintValue = 1.0f;
    ScatterSettings scatter;
    std::string importPath;
    float importLow = 0.0f;
    float importHigh = 20.0f;
    bool stroking = false;
    /// The Level brush's goal, in the terrain's own space.
    float levelHeight = 0.0f;
};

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
    BrushState brush;

    // Panels
    bool showHierarchy = true;
    bool showInspector = true;
    bool showAssets = true;
    bool showConsole = true;
    bool showDemo = false;
    std::string hierarchyFilter;
    std::string assetFilter;
    std::string componentFilter;
    AssetEntry assets;
    double assetRescanTimer = 0.0;
    std::string selectedAsset;
    bool resetLayout = true;

    // Popups
    std::optional<PendingAction> pending;
    bool openSaveAs = false;
    bool openNewScene = false;
    bool openNewTerrain = false;
    int newTerrainCells = 128;
    float newTerrainCellSize = 1.0f;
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
    /// A spline point under the mouse takes clicks before a gizmo that covers it.
    bool overSplinePoint = false;
    [[nodiscard]] ModelBounds modelBounds() const;
    /// Tests a ray against the triangles an entity draws.
    [[nodiscard]] ExactPick exactPick() const;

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

// Splines in the scene view and the inspector (SplineTool.cpp).
/// Draws every spline, with the points and handles of the selected one.
void drawSplines(Context& ctx, ImDrawList* draw);
/// Handles a click in the scene view: selects a point, a handle, or a spline
/// by its line; with Shift, adds a point. False if it was meant for something else.
bool clickSplines(Context& ctx);
/// True while the mouse is on a point or handle other than the selected one,
/// so a click should reach it and not a gizmo that covers it.
bool overSplinePoint(Context& ctx);
/// The gizmo for the selected point: moves it, leans it, or changes its width.
/// Returns true while it is dragged.
bool splineGizmo(Context& ctx, const float* snap);
/// The selected point's settings, above the Spline component's fields.
void drawSplineInspector(Context& ctx, bool& committed);

// Brushes in the scene view and the inspector (TerrainTool.cpp).
/// The brush with a name such as "raise" (see EditorOptions), or None.
BrushTool brushNamed(std::string_view name);
/// Whether dragging in the scene view paints rather than selects.
bool brushActive(Context& ctx);
/// Draws the brush under the mouse and applies it while the button is down.
void updateBrush(Context& ctx, ImDrawList* draw, bool hovered, bool active);
/// The brushes and their settings, above the components of a terrain.
void drawBrushInspector(Context& ctx);
/// Where the mouse points on a terrain, if it does.
std::optional<Vec3> groundUnderMouse(Context& ctx);

void handleShortcuts(Context& ctx);

/// Editors for one reflected field. Returns true while the value changes;
/// sets `committed` when an edit finishes (the moment to record undo).
bool drawField(const FieldInfo& field, void* component, bool& committed);

} // namespace editor
} // namespace splitter
