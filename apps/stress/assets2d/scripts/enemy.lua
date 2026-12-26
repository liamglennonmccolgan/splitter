-- Circles its starting place and turns red now and then.
local Enemy = {}

function Enemy:start()
  self.home = world.get(self.entity, "Transform2D").position
  self.phase = math.random() * 6
end

function Enemy:update(dt)
  self.phase = self.phase + dt * 2
  local t = world.get(self.entity, "Transform2D")
  t.position.x = self.home.x + math.cos(self.phase)
  t.position.y = self.home.y + math.sin(self.phase)
  world.set(self.entity, "Transform2D", t)
  if self.phase % 3 < dt * 2 then
    local sprite = world.get(self.entity, "Sprite")
    sprite.color = {r = 1, g = math.random(), b = 0.4, a = 1}
    world.set(self.entity, "Sprite", sprite)
  end
end

return Enemy
