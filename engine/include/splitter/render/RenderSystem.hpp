#pragma once

#include <functional>

#include "splitter/assets/AssetCache.hpp"
#include "splitter/core/Math.hpp"
#include "splitter/render/Shader2D.hpp"
#include "splitter/render/Texture.hpp"

namespace splitter {

class World;
class Renderer2D;
struct CameraView;

/// Where an entity was before the latest simulation step. The runtime stores
/// it so rendering can blend between steps (see Application::fixedAlpha).
/// Not registered: it is never saved or scripted.
struct PreviousTransform2D {
    Vec2 position;
    float rotation = 0.0f;
};

/// Records every entity's Transform2D into PreviousTransform2D. Call right
/// before each fixed simulation step.
void snapshotTransforms(World& world);

/// Render extraction: reads cameras, tilemaps, and sprites from the world and
/// submits one frame to the renderer. `alpha` blends from the previous step
/// (0) to the current one (1).
/// `overlay`, if given, draws extra things (such as a HUD) into the same frame.
/// `view`, if given, replaces the scene's Camera2D (an editor camera).
/// Without `shaders`, entities with a SpriteShader are drawn as if they had none.
void renderWorld(World& world, Renderer2D& renderer, AssetCache<Texture>& textures, float alpha,
                 const std::function<void(Renderer2D&)>& overlay = {},
                 const CameraView* view = nullptr, AssetCache<Shader2D>* shaders = nullptr);

} // namespace splitter
