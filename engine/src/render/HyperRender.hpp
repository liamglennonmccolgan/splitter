#pragma once
// Draws HyperShapes and the cells of a hyperspace (private to render).

namespace splitter {

class World;
class Renderer3D;
class RenderAssets3D;
class HyperSystem;

/// Submits every visible HyperShape, and the cells of `hyper`'s space when its
/// HyperStructure asks for them. Called by renderWorld3D.
void drawHyperGeometry(World& world, Renderer3D& renderer, RenderAssets3D& assets, float alpha,
                       const HyperSystem* hyper);

} // namespace splitter
