-- A lake full of floating crates, and a tank of free liquid that keeps being refilled
-- and spilled into it.
local Flood = {}

local CRATES = 300
local PARTICLES = 8000

function Flood:start()
  math.randomseed(5)
  for _ = 1, stress.count(CRATES) do
    local size = 0.6 + math.random() * 0.8
    local crate = world.spawnPrefab("prefabs/float_crate.json",
      {x = math.random() * 50 - 25, y = 1 + math.random() * 4, z = math.random() * 50 - 25})
    world.set(crate, "Transform3D", {scale = {x = size, y = size, z = size}})
    world.set(crate, "RigidBody", {mass = 500 * size ^ 3})
  end
  local tank = world.spawn("spill")
  world.set(tank, "Transform3D", {position = {x = 0, y = 4, z = 18}})
  world.set(tank, "Fluid", {size = {x = 4, y = 2, z = 2}, maxParticles = stress.count(PARTICLES)})
  world.set(tank, "LiquidSurface", {color = {r = 0.3, g = 0.1, b = 0.05, a = 1}})
  local tap = world.spawn("tap")
  world.set(tap, "Transform3D", {position = {x = 0, y = 6, z = 18}})
  world.set(tap, "FluidSource", {fluid = "spill", radius = 0.8, velocity = {x = 0, y = -2, z = 0}})
  -- A shelf that the liquid pools on and runs off.
  local shelf = world.spawn("shelf")
  world.set(shelf, "Transform3D", {position = {x = 0, y = 2, z = 18}, scale = {x = 10, y = 0.5, z = 6}})
  world.set(shelf, "MeshRenderer", {color = {r = 0.5, g = 0.5, b = 0.5, a = 1}})
  world.set(shelf, "Collider", {})
end

return Flood
