-- Click-to-move: a left click sends the hero to the spot under the cursor.
-- The hero's NavAgent finds the way and drives its CharacterController, so
-- walls, the gate, and other walkers are steered around, and the mud patch
-- (a NavArea that costs more to cross) is avoided when there is a way round.
-- The robot's animation graph (anims/robot.anim.json) blends idle and walk by
-- how fast the hero moves; F pulls its "wave" trigger, also while walking.
local Hero = {}

local CLICK_RANGE = 500    -- meters along the camera ray
local DOT_SPACING = 0.6    -- meters between path dots
local PATH_COLOR = {r = 1, g = 0.9, b = 0.45, a = 0.9}
local HIDDEN = {x = 0, y = -5, z = 0}

function Hero:start()
  self.marker = world.find("marker")
  self.path = nil
end

function Hero:moveTo(point)
  -- Snap the clicked point (a roof, a wall top) to the nearest walkable ground.
  local target = nav.nearest(point, 3)
  if not target then
    return
  end
  nav.setDestination(self.entity, target)
  self.path = nav.findPath(world.get(self.entity, "Transform3D").position, target)
  world.set(self.marker, "Transform3D", {position = {x = target.x, y = target.y + 0.03, z = target.z}})
end

function Hero:drawPath()
  local here = world.get(self.entity, "Transform3D").position
  local from = here
  for i = 2, #self.path do
    local to = self.path[i]
    local dx, dz = to.x - from.x, to.z - from.z
    local steps = math.max(1, math.floor(math.sqrt(dx * dx + dz * dz) / DOT_SPACING))
    for s = 1, steps do
      local t = s / steps
      local x, y = camera.toScreen({x = from.x + dx * t, y = from.y + 0.05, z = from.z + dz * t})
      if x then
        ui.rect(x - 2, y - 2, 4, 4, PATH_COLOR)
      end
    end
    from = to
  end
end

function Hero:update(dt)
  if input.pressed("move") then
    local mx, my = input.mouse()
    local origin, direction = camera.ray(mx, my)
    local hit, point = physics.raycast(origin, direction, CLICK_RANGE, self.entity)
    if hit then
      self:moveTo(point)
    end
  end

  local agent = world.get(self.entity, "NavAgent")
  if agent.moving and self.path then
    self:drawPath()
  else
    self.path = nil
    world.set(self.marker, "Transform3D", {position = HIDDEN})
  end
  if input.pressed("wave") then
    anim.trigger(self.entity, "wave")
  end

  if input.pressed("restart") then
    scene.load(scene.current())
  end
  if input.pressed("quit") then
    game.quit()
  end
end

return Hero
