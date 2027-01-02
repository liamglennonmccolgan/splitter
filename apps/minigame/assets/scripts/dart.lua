-- A spore dart (DartBehavior.cs): beats the rat, and is gone once it touches anything or
-- leaves the picture.
local shared = require("scripts/shared.lua")

local Dart = {}

local MARGIN = 20      -- interface pixels past the edge where all of it is out of sight
local LONGEST = 30     -- seconds; the original keeps darts that are never seen forever

function Dart:start()
  self.seen, self.age = false, 0
end

function Dart:update(dt)
  self.age = self.age + dt
  local x, y = camera.toScreen(world.get(self.entity, "Transform3D").position)
  local w, h = ui.size()
  local visible = x and x > -MARGIN and y > -MARGIN and x < w + MARGIN and y < h + MARGIN
  if visible then
    self.seen = true
  elseif self.seen or self.age > LONGEST then
    world.destroy(self.entity)
  end
end

function Dart:onContact(other)
  if world.name(other) == "player" then
    world.destroy(other)
    shared.over = true
  end
  world.destroy(self.entity)
end

return Dart
