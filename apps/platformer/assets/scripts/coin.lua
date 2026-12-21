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
end

-- Coins are triggers, so physics reports the player passing through them.
function Coin:onContact(other)
  if world.name(other) ~= "player" then
    return
  end
  audio.play("sounds/coin.wav", {bus = "pickups", volume = 0.7})
  particles.spawn("effects/coin_sparkle.particles.json", world.get(self.entity, "Transform2D").position)
  world.destroy(self.entity)
  local left = 0
  for _, e in ipairs(world.each("Collider2D")) do
    if world.name(e) == "coin" then
      left = left + 1
    end
  end
  log("Coin! " .. left .. " left")
end

return Coin
