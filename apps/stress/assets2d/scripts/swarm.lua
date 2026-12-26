-- Enemies that each run a script, a rain of bullets that come and go all the time, and a
-- heap of loose bodies.
local Swarm = {}

local ENEMIES = 1500
local BULLETS_PER_STEP = 20
local BODIES = 1200

function Swarm:start()
  math.randomseed(7)
  for i = 1, stress.count(ENEMIES) do
    world.spawnPrefab("prefabs/enemy.json", {x = math.random() * 50 - 25, y = 12 + math.random() * 16})
  end
  local columns = 60
  for i = 0, stress.count(BODIES) - 1 do
    world.spawnPrefab("prefabs/body.json",
      {x = (i % columns - columns / 2) * 0.75, y = 0.5 + (i // columns) * 0.75})
  end
  self.angle = 0
end

function Swarm:update()
  for _ = 1, stress.count(BULLETS_PER_STEP) do
    self.angle = self.angle + 2.4
    local bullet = world.spawnPrefab("prefabs/bullet.json", {x = 0, y = 20})
    world.set(bullet, "RigidBody2D", {
      velocity = {x = math.cos(self.angle) * 12, y = math.sin(self.angle) * 12}})
  end
end

return Swarm
