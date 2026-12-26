-- Lives for a second and a half.
local Bullet = {}

function Bullet:start()
  self.left = 1.5
end

function Bullet:update(dt)
  self.left = self.left - dt
  if self.left <= 0 then
    world.destroy(self.entity)
  end
end

return Bullet
