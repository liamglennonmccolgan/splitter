-- Follows the player smoothly and stays inside the level's bounds.
local Camera = {}

function Camera:start()
  self.target = world.find("player")
  self.level = world.find("level")
end

function Camera:update(dt)
  if not world.alive(self.target) then
    self.target = world.find("player")
    return
  end
  local me = world.get(self.entity, "Transform2D")
  local player = world.get(self.target, "Transform2D").position
  local view = world.get(self.entity, "Camera2D").viewHeight

  -- Ease toward the player: closes about 90% of the gap every quarter second.
  local ease = 1 - 0.0001 ^ dt
  local x = me.position.x + (player.x - me.position.x) * ease
  local y = me.position.y + (player.y + 1.5 - me.position.y) * ease

  -- Keep the view inside the tilemap (assumes a 16:9 window).
  local map = world.get(self.level, "Tilemap")
  local origin = world.get(self.level, "Transform2D").position
  local halfW, halfH = view * 16 / 9 / 2, view / 2
  local width = #map.rows[1] * map.tileSize
  local height = #map.rows * map.tileSize
  x = math.max(origin.x + halfW, math.min(origin.x + width - halfW, x))
  y = math.max(origin.y - height + halfH, math.min(origin.y - halfH, y))

  world.set(self.entity, "Transform2D", {position = {x = x, y = y}})
end

return Camera
