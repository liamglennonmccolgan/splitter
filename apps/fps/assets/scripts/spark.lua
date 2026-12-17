-- Shrinks a shot's spark to nothing, then removes it.
local Spark = {}

local LIFETIME = 0.25 -- seconds

function Spark:start()
  self.age = 0
  self.size = world.get(self.entity, "Transform3D").scale.x
end

function Spark:update(dt)
  self.age = self.age + dt
  if self.age >= LIFETIME then
    world.destroy(self.entity)
    return
  end
  local s = self.size * (1 - self.age / LIFETIME)
  world.set(self.entity, "Transform3D", {scale = {x = s, y = s, z = s}})
end

return Spark
