-- Click-to-move: a left click sends the hero to the spot under the cursor.
-- The hero's NavAgent finds the way and drives its CharacterController, so
-- walls, the gate, and other walkers are steered around, and the mud patch
-- (a NavArea that costs more to cross) is avoided when there is a way round.
-- The robot model's clips follow along: "walk" while moving, "idle" when
-- standing, and "wave" (F) once, until it ends or the hero sets off.
local Hero = {}

local WALK_SPEED = 2.5     -- walk clip speed that matches the NavAgent's 5 m/s

local CLICK_RANGE = 500    -- meters along the camera ray
local DOT_SPACING = 0.6    -- meters between path dots
local PATH_COLOR = {r = 1, g = 0.9, b = 0.45, a = 0.9}
local HIDDEN = {x = 0, y = -5, z = 0}

function Hero:start()
  self.marker = world.find("marker")
  self.path = nil
  self.waving = false
end

-- Picks the clip for what the hero is doing; anim.play keeps a clip that is
-- already playing, so this can run every frame.
function Hero:animate(moving)
  if moving then
    self.waving = false
    anim.play(self.entity, "walk", {speed = WALK_SPEED, loop = true})
  elseif input.pressed("wave") then
    self.waving = true
    anim.play(self.entity, "wave", {speed = 1, loop = false})
  elseif not self.waving then
    anim.play(self.entity, "idle", {speed = 1, loop = true})
  end
end

function Hero:onAnimationEnd(event)
  if event.clip == "wave" then
    self.waving = false
  end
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
  self:animate(agent.moving)

  if input.pressed("restart") then
    scene.load(scene.current())
  end
  if input.pressed("quit") then
    game.quit()
  end
end

return Hero
