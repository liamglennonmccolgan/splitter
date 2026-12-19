-- Walking with the keyboard, for the overworld: WASD or the arrow keys move
-- the hero relative to the camera, so "forward" is always into the screen.
local Walk = {}

local SPEED = 5 -- meters per second

function Walk:start()
  self.camera = world.find("camera")
end

function Walk:update(dt)
  local x, z = 0, 0
  if input.down("walkForward") then z = z - 1 end
  if input.down("walkBack") then z = z + 1 end
  if input.down("walkLeft") then x = x - 1 end
  if input.down("walkRight") then x = x + 1 end
  local move = {x = 0, y = 0, z = 0}
  if (x ~= 0 or z ~= 0) and self.camera then
    -- The camera's heading, flattened onto the ground.
    local f = math3d.forward(world.get(self.camera, "Transform3D").rotation)
    local len = math.sqrt(f.x * f.x + f.z * f.z)
    if len > 1e-4 then
      local fx, fz = f.x / len, f.z / len -- forward
      local rx, rz = -fz, fx              -- right
      local mx, mz = rx * x - fx * z, rz * x - fz * z
      local m = math.sqrt(mx * mx + mz * mz)
      move = {x = mx / m * SPEED, y = 0, z = mz / m * SPEED}
    end
  end
  world.set(self.entity, "CharacterController", {move = move})
end

return Walk
