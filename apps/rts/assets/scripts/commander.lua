-- The player's hand: spawns the army, turns mouse drags into selections and
-- right clicks into move orders, and draws the selection box and health-bar
-- style markers over selected units. Units themselves have no scripts; the
-- RTS kit (rts.*) and their NavAgents do the work.
local Commander = {}

-- Squads to spawn: where, how many, and what color.
local SQUADS = {
  {center = {x = -14, z = 18}, count = 120, color = {r = 0.25, g = 0.45, b = 0.9, a = 1}},
  {center = {x = 14, z = 18}, count = 120, color = {r = 0.2, g = 0.7, b = 0.55, a = 1}},
}
local SPACING = 1.3          -- meters between units in a block
local SPEED = 5              -- meters per second
local ORDER_RANGE = 500      -- meters along the camera ray
local BOX_COLOR = {r = 0.5, g = 1, b = 0.5, a = 0.9}
local MARK_COLOR = {r = 0.4, g = 1, b = 0.4, a = 0.95}

function Commander:spawnSquad(squad)
  local columns = math.ceil(math.sqrt(squad.count))
  for i = 0, squad.count - 1 do
    local row, column = i // columns, i % columns
    local unit = world.spawn("unit")
    world.set(unit, "Transform3D", {
      position = {x = squad.center.x + (column - columns / 2) * SPACING, y = 0,
                  z = squad.center.z + (row - columns / 2) * SPACING},
      scale = {x = 0.4, y = 0.45, z = 0.4}})
    world.set(unit, "MeshRenderer", {mesh = "capsule", color = squad.color, offset = {x = 0, y = 1, z = 0}})
    world.set(unit, "NavAgent", {radius = 0.4, height = 0.9, speed = SPEED})
    world.set(unit, "Selectable", {radius = 0.5, height = 0.45})
    -- Dust kicked up per meter marched (nothing while standing still).
    world.set(unit, "ParticleEmitter", {effect = "effects/march_dust.particles.json"})
  end
end

function Commander:start()
  for _, squad in ipairs(SQUADS) do
    self:spawnSquad(squad)
  end
  self.marker = world.find("marker")
  self.markerTime = 0
end

function Commander:order()
  local mx, my = input.mouse()
  local origin, direction = camera.ray(mx, my)
  local hit, point = physics.raycast(origin, direction, ORDER_RANGE)
  if hit and rts.move(point) > 0 then
    -- The ring effect is a circle on the XY plane: turning its +Y to +Z lays it flat.
    particles.spawn("effects/order_ring.particles.json", {x = point.x, y = point.y + 0.1, z = point.z}, {x = 0, y = 0, z = 1})
    world.set(self.marker, "Transform3D", {position = {x = point.x, y = point.y + 0.03, z = point.z}})
    self.markerTime = 0.6
  end
end

function Commander:update(dt)
  local mx, my = input.mouse()
  if input.pressed("select") then
    self.dragFrom = {x = mx, y = my}
  end
  if self.dragFrom then
    local x0, y0 = math.min(self.dragFrom.x, mx), math.min(self.dragFrom.y, my)
    local w, h = math.abs(mx - self.dragFrom.x), math.abs(my - self.dragFrom.y)
    if w > 3 or h > 3 then
      ui.rect(x0, y0, w, h, BOX_COLOR, true)
    end
    if input.released("select") then
      rts.select(self.dragFrom.x, self.dragFrom.y, mx, my, input.down("addToSelection"))
      self.dragFrom = nil
    end
  end
  if input.pressed("order") then
    self:order()
  end
  if input.pressed("stop") then
    rts.stop()
  end

  -- A small bar over each selected unit.
  for _, unit in ipairs(rts.selected()) do
    local p = world.get(unit, "Transform3D").position
    local x, y = camera.toScreen({x = p.x, y = p.y + 1.2, z = p.z})
    if x then
      ui.rect(x - 6, y - 2, 12, 3, MARK_COLOR)
    end
  end

  self.markerTime = self.markerTime - dt
  if self.markerTime <= 0 then
    world.set(self.marker, "Transform3D", {position = {x = 0, y = -5, z = 0}})
  end

  if input.pressed("restart") then
    scene.load(scene.current())
  end
  if input.pressed("quit") then
    game.quit()
  end
end

return Commander
