-- Sends the mushrooms, one every five seconds (SpawnShrooms.cs).
local shared = require("scripts/shared.lua")

local Shrooms = {}

local INTERVAL = 5

function Shrooms:start()
  self.sent, self.timer = 0, INTERVAL
end

function Shrooms:update(dt)
  self.timer = self.timer + dt
  if self.timer < INTERVAL or self.sent >= shared.SHROOMS then return end
  self.timer = self.timer - INTERVAL
  self.sent = self.sent + 1
  local center = world.get(self.entity, "Transform3D").position
  world.spawnPrefab("prefabs/shroom.json", shared.ringPoint(center))
end

return Shrooms
