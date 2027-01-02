-- A thrown rock (MissileBehavior.cs): beats every mushroom it hits, until it disappears.
local shared = require("scripts/shared.lua")

local Missile = {}

function Missile:start()
  self.left = self.left or math.huge -- seconds
end

function Missile:update(dt)
  self.left = self.left - dt
  if self.left <= 0 then world.destroy(self.entity) end
end

function Missile:onContact(other)
  local hit = world.parent(other) or other -- a mushroom is hit at its cap or its stem
  if world.name(hit) == "shroom" then
    world.destroy(hit)
    shared.shrooms = shared.shrooms - 1
    self.left = math.min(self.left or math.huge, 2)
  else
    self.left = math.min(self.left or math.huge, 4)
  end
end

return Missile
