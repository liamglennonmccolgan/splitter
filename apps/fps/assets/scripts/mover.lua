-- Slides a kinematic platform back and forth along X. Anything standing on it
-- rides along, and it shoves crates out of its way.
local Mover = {}

local DISTANCE = 4  -- meters either side of where it starts
local PERIOD = 8    -- seconds for a full trip there and back

function Mover:start()
  self.origin = world.get(self.entity, "Transform3D").position
  self.time = 0
end

function Mover:update(dt)
  if net.role() == "client" then return end
  self.time = self.time + dt
  local offset = math.sin(self.time * 2 * math.pi / PERIOD) * DISTANCE
  local o = self.origin
  world.set(self.entity, "Transform3D", {position = {x = o.x + offset, y = o.y, z = o.z}})
end

return Mover
