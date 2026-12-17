-- Bobs gently and disappears with a sound when the player touches it.
local Coin = {}

function Coin:start()
  self.home = world.get(self.entity, "Transform2D").position
  self.time = self.home.x * 0.7 -- out of phase with its neighbours
end

function Coin:update(dt)
  self.time = self.time + dt
  local y = self.home.y + math.sin(self.time * 4) * 0.08
  world.set(self.entity, "Transform2D", {position = {y = y}})

  local player = world.find("player")
  if player and platformer.overlaps(self.entity, player) then
    audio.play("sounds/coin.wav", 0.7)
    world.destroy(self.entity)
    local left = #world.each("TileCollider") - 2 -- minus the player and the goal
    log("Coin! " .. left .. " left")
  end
end

return Coin
