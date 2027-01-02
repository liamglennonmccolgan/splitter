-- Keeps rocks to pick up around the tree (SpawnMissiles.cs).
local shared = require("scripts/shared.lua")

local Rocks = {}

local MOST = 6        -- lying around at once
local INTERVAL = 3    -- seconds between looking for missing ones

-- Any orientation, each as likely as the others.
local function randomRotation()
  local a, b, c = math.random(), math.random() * 2 * math.pi, math.random() * 2 * math.pi
  local p, q = math.sqrt(1 - a), math.sqrt(a)
  return {x = p * math.sin(b), y = p * math.cos(b), z = q * math.sin(c), w = q * math.cos(c)}
end

function Rocks:spawn()
  local center = world.get(self.entity, "Transform3D").position
  local rock = world.spawnPrefab("prefabs/rock.json", shared.ringPoint(center))
  world.set(rock, "Transform3D", {rotation = randomRotation()})
end

function Rocks:start()
  self.timer = 0
  for _ = 1, MOST do self:spawn() end
end

function Rocks:update(dt)
  self.timer = self.timer + dt
  if self.timer < INTERVAL then return end
  self.timer = 0
  local count = 0
  for _, entity in ipairs(world.each("Collider")) do
    if world.name(entity) == "rock" then count = count + 1 end
  end
  if count < MOST then self:spawn() end
end

return Rocks
