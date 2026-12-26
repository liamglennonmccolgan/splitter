#pragma once
// The Splitter editor: a GameTool that turns any running Game into an editor
// for its own scenes. Because it attaches to the game rather than replacing
// it, a game's own C++ components and systems work in the editor (in the
// inspector and in play mode) with no extra code.
//
//     splitter::Game game(config, settings);   // or your Game subclass
//     if (splitter::editorRequested(argc, argv)) {
//         splitter::attachEditor(game, splitter::editorOptions(argc, argv));
//     }
//     return game.run();
//
// Panels: Scene (the game's view with an editor camera, click to select,
// move/rotate/scale gizmos), Hierarchy, Inspector (every registered
// component and field), Assets, and Console. Play/Pause/Step/Stop run the
// game on a copy of the scene. Save writes canonical scene JSON.
//
// The UI is Dear ImGui, drawn with SDL's renderer on top of the game. Games
// that never attach an editor do not link it (it is the Splitter::Editor
// CMake target).

#include "splitter/runtime/Game.hpp"

#include <memory>
#include <string>

namespace splitter {

class EditorState;

/// Start-up choices, also settable from the command line (see editorOptions),
/// so a person or a tool can open the editor in a known state, for example
/// to take a screenshot of a selected entity.
struct EditorOptions {
    /// Select the first entity with this name.
    std::string select;
    /// Take up a brush: raise, level, smooth, roughen, paint, holes, or scatter.
    std::string brush;
    /// Open a particle effect (an asset path) and move the camera to it.
    std::string effect;
    /// Start in play mode.
    bool play = false;
};

class Editor final : public GameTool {
public:
    explicit Editor(EditorOptions options = {});
    ~Editor() override;

    /// The editor's model (selection, undo, play mode, files). Valid after the
    /// game has started; null before.
    [[nodiscard]] EditorState* state();

    bool onStart(Game& game) override;
    bool onEvent(Game& game, SDL_Event& event) override;
    bool shouldSimulate(Game& game) override;
    void onFrame(Game& game, double delta) override;
    void onOverlay(Game& game) override;
    void onSceneLoaded(Game& game) override;
    void onShutdown(Game& game) override;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

/// True if the command line asks for the editor (`--editor`).
bool editorRequested(int argc, char** argv);

/// Reads `--select NAME`, `--brush NAME`, `--effect PATH`, and `--play` from the command line.
EditorOptions editorOptions(int argc, char** argv);

/// Adds an Editor to `game` (before run()) and returns it.
Editor& attachEditor(Game& game, EditorOptions options = {});

} // namespace splitter
