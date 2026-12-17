-- Shows how many coins the player has collected, top-left of the screen.
local Hud = {}

local function coinsLeft()
  local left = 0
  for _, e in ipairs(world.each("Collider2D")) do
    if world.name(e) == "coin" then
      left = left + 1
    end
  end
  return left
end

function Hud:start()
  self.total = coinsLeft()
end

function Hud:update(dt)
  local got = self.total - coinsLeft()
  world.set(self.entity, "ScreenText", {text = "Coins: " .. got .. " / " .. self.total})
end

return Hud
