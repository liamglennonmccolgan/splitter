-- Walks from place to place and waves now and then.
local Walker = {}

function Walker:start()
  self.home = world.get(self.entity, "Transform3D").position
  self.pause = math.random() * 2
  anim.set(self.entity, "blinkRate", 0.7 + math.random() * 0.6)
end

function Walker:update(dt)
  self.pause = self.pause - dt
  if self.pause > 0 then return end
  self.pause = 2 + math.random() * 4
  if math.random() < 0.3 then
    anim.trigger(self.entity, "wave")
  end
  nav.setDestination(self.entity, {x = self.home.x + math.random() * 10 - 5, y = 0,
                                   z = self.home.z + math.random() * 10 - 5})
end

return Walker
