-- Towers of crates knocked down by heavy balls: thousands of bodies, most of them
-- moving at first and most of them asleep later.
local Demolition = {}

local CRATES = 2500
local HEIGHT = 12        -- crates in a tower
local FIRE_EVERY = 0.5   -- seconds
local MAX_BALLS = 24

function Demolition:start()
  math.randomseed(3)
  local towers = math.max(1, stress.count(CRATES) // (HEIGHT * 4))
  local columns = math.ceil(math.sqrt(towers * 2))
  for t = 0, towers - 1 do
    local x, z = (t % columns - columns / 2) * 5, 12 - (t // columns) * 5
    for y = 0, HEIGHT - 1 do
      for i = 0, 3 do
        world.spawnPrefab("prefabs/crate.json",
          {x = x + (i % 2) * 1.02, y = 0.5 + y * 1.001, z = z + (i // 2) * 1.02})
      end
    end
  end
  self.wait, self.balls, self.width = 0.5, {}, columns * 5
end

function Demolition:update(dt)
  self.wait = self.wait - dt
  if self.wait > 0 then return end
  self.wait = FIRE_EVERY
  if #self.balls >= MAX_BALLS then
    world.destroy(table.remove(self.balls, 1))
  end
  local ball = world.spawnPrefab("prefabs/wrecking_ball.json",
    {x = (math.random() - 0.5) * self.width, y = 6, z = 34})
  world.set(ball, "RigidBody", {velocity = {x = 0, y = 4, z = -32}})
  self.balls[#self.balls + 1] = ball
end

return Demolition
