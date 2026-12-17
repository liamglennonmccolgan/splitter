-- Press G to slide the gate open or shut. It is a static collider, so moving
-- it rebuilds the navmesh tiles around it: paths through the wall appear and
-- disappear, and anyone walking re-routes.
local Gate = {}

local SLIDE = 6.6   -- meters to the side when open
local SPEED = 4     -- meters per second

function Gate:start()
  self.closedX = world.get(self.entity, "Transform3D").position.x
  self.open = false
end

function Gate:update(dt)
  if input.pressed("gate") then
    self.open = not self.open
  end
  local position = world.get(self.entity, "Transform3D").position
  local target = self.open and self.closedX - SLIDE or self.closedX
  if position.x ~= target then
    local step = SPEED * dt
    if math.abs(target - position.x) <= step then
      position.x = target
    elseif target < position.x then
      position.x = position.x - step
    else
      position.x = position.x + step
    end
    world.set(self.entity, "Transform3D", {position = position})
  end
end

return Gate
