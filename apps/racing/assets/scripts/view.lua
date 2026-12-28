-- Follows the truck from above, from farther away the faster it goes (the kit's view.gd).
local shared = require("scripts/shared.lua")

local View = {}

function View:start()
  self.truck = world.find("truck")
  self.camera = world.find("camera")
  self.distance = 16
end

function View:update(dt)
  local at = world.get(self.entity, "Transform3D").position
  local to = world.get(self.truck, "Transform3D").position
  local t = dt * 4
  world.set(self.entity, "Transform3D", {position = {
    x = at.x + (to.x - at.x) * t, y = at.y + (to.y - at.y) * t, z = at.z + (to.z - at.z) * t
  }})
  local speed = math.min(math.abs(shared.speed), 1)
  self.distance = self.distance + (10 + speed * 10 - self.distance) * dt * 0.5
  world.set(self.camera, "LocalTransform3D", {position = {x = 0, y = 0, z = self.distance}})
end

return View
