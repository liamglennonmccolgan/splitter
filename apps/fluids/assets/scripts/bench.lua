-- The fluid bench: what the mouse does to the liquids, the buttons, and the
-- readings. The tank holds a Fluid (particles), the pool a Water (one surface).
local Bench = {}

local REACH = 100            -- meters along the camera ray
local RADIUS = {stir = 0.45, blast = 0.8, pour = 0.2, drain = 0.35}
local POUR = 0.4             -- cubic meters per second
local HOLD = 10              -- how eagerly held things follow the mouse, per second
local FASTEST = 6            -- meters per second that the mouse can move things at
local ROCK_ANGLE = math.rad(9)
local ROCK_TIME = 1.9        -- seconds to and fro: about as long as a wave takes
local DAM_LIFT = 1.35
local BED_LIFT = 0.55
local HISTORY = 120          -- readings in the graph,
local EVERY = 5              -- one for so many steps
local HIDDEN = {x = 0, y = -5, z = 0}

local TOOLS = {
  press = "Hold to push a ball into a liquid",
  stir = "Drag through a liquid to stir it",
  blast = "Click a liquid to blow it apart",
  pour = "Hold over a liquid to add more",
  drain = "Hold over a liquid to take some away",
  drop = "Click a liquid to drop something in: a ball, a crate, an iron ball",
}
local DROPS = {"prefabs/float_ball.json", "prefabs/float_crate.json", "prefabs/iron_ball.json"}

local LIQUIDS = {
  {name = "water"},
  {name = "oil", viscosity = 0.5, friction = 0.1, density = 0.9, clarity = 0.6, color = {r = 0.45, g = 0.3, b = 0.03, a = 1}},
  {name = "honey", viscosity = 2, friction = 0.1, density = 1.4, clarity = 0.3, color = {r = 0.8, g = 0.36, b = 0.02, a = 1}},
  {name = "slime", viscosity = 0.6, friction = 0.1, cohesion = 0.3, density = 1.2, clarity = 0.3,
   color = {r = 0.12, g = 0.5, b = 0.06, a = 1}},
}

local HIGH = {r = 0.45, g = 0.85, b = 1, a = 1}
local LOW = {r = 0.25, g = 0.5, b = 0.8, a = 1}
local PANEL = {r = 0.06, g = 0.09, b = 0.16, a = 0.8}
local TITLE = {r = 0.96, g = 0.78, b = 0.3, a = 1}
local GRAPH = {x = 247, y = 110} -- pixels
local TANK_TOP = {r = 1, g = 0.7, b = 0.3, a = 1}

local function add(a, b, k)
  return {x = a.x + b.x * k, y = a.y + b.y * k, z = a.z + b.z * k}
end
local function dot(a, b)
  return a.x * b.x + a.y * b.y + a.z * b.z
end
local function limit(v, most)
  local size = math.sqrt(dot(v, v))
  return size > most and add({x = 0, y = 0, z = 0}, v, most / size) or v
end
local function toward(value, goal, step)
  return math.max(value - step, math.min(value + step, goal))
end

function Bench:start()
  self.tool = "press"
  self.kind = 1
  self.speed = 1
  self.home = {}
  for _, name in ipairs({"dam", "bed"}) do
    local e = world.find(name)
    -- The dam moves within the tank, the bed on its own.
    self.home[name] = world.get(e, name == "dam" and "LocalTransform3D" or "Transform3D").position
  end
  self:startOver()
  self:showButtons()
end

-- New liquid, and everything where it was. The tools stay as they are.
function Bench:startOver()
  self:letGo()
  for _, name in ipairs({"tank liquid", "pool water", "float ball", "float crate", "iron ball"}) do
    local e = world.find(name)
    while e do
      world.destroy(e)
      e = world.find(name)
    end
  end
  self.damOpen, self.bedUp, self.swell, self.rocking = false, false, false, false
  self.sway, self.phase = 0, 0 -- how far the rocking has got going, 0 to 1, and seconds of it
  self.lift = {dam = 0, bed = 0}
  self:place()
  self.pool = world.spawnPrefab("prefabs/pool_water.json")
  self.tank = world.spawnPrefab("prefabs/tank_liquid.json")
  local liquid = LIQUIDS[self.kind]
  world.set(self.tank, "Fluid", {viscosity = liquid.viscosity, cohesion = liquid.cohesion,
                                 friction = liquid.friction, density = liquid.density})
  world.set(self.tank, "LiquidSurface", {color = liquid.color, clarity = liquid.clarity})
  self.expected = nil
  self.steps = 0
  self.history = {}
end

-- Moves the solid parts to where they should be.
function Bench:place()
  world.set(world.find("dam"), "LocalTransform3D",
            {position = add(self.home.dam, {x = 0, y = 1, z = 0}, self.lift.dam)})
  world.set(world.find("bed"), "Transform3D",
            {position = add(self.home.bed, {x = 0, y = 1, z = 0}, self.lift.bed)})
  local sway = self.sway * self.sway * (3 - 2 * self.sway)
  local angle = sway * ROCK_ANGLE * math.sin(self.phase * 2 * math.pi / ROCK_TIME)
  world.set(world.find("tank"), "Transform3D", {rotation = math3d.euler(0, 0, angle)})
end

function Bench:showButtons()
  for tool in pairs(TOOLS) do
    ui.setClass(self.entity, tool, "on", tool == self.tool)
  end
  ui.setClass(self.entity, "dam", "on", self.damOpen)
  ui.setClass(self.entity, "tilt", "on", self.rocking)
  ui.setClass(self.entity, "bed", "on", self.bedUp)
  ui.setClass(self.entity, "swell", "on", self.swell)
  ui.setClass(self.entity, "slow", "on", self.speed < 1)
  ui.setClass(self.entity, "pause", "on", self.paused == true)
  ui.setText(self.entity, "liquid", "L Liquid: " .. LIQUIDS[self.kind].name)
  ui.setText(self.entity, "help", TOOLS[self.tool] ..
             ". Drag solid things, right-drag to look, wheel to zoom.")
end

-- A button, or its key.
function Bench:act(what)
  if TOOLS[what] then
    self:letGo()
    self.tool = what
  elseif what == "dam" then
    self.damOpen = not self.damOpen
  elseif what == "tilt" then
    self.rocking = not self.rocking
  elseif what == "bed" then
    self.bedUp = not self.bedUp
  elseif what == "swell" then
    self.swell = not self.swell
    world.set(self.pool, "Water", {waveHeight = self.swell and 0.12 or 0, waveLength = 1.8})
  elseif what == "liquid" then
    self.kind = self.kind % #LIQUIDS + 1
    self:startOver()
  elseif what == "slow" then
    self.speed = self.speed == 1 and 0.2 or 1
  elseif what == "pause" then
    self.paused = not self.paused
  elseif what == "reset" then
    self:startOver()
  end
  game.setTimeScale(self.paused and 0 or self.speed)
  self:showButtons()
end

function Bench:onUi(event)
  if event.type == "click" then
    self:act(event.id)
  end
end

-- --- The mouse ---------------------------------------------------------------------------

-- The first thing under the mouse that can be dragged, looking through glass.
local function draggable(from, direction)
  local start = from
  local before = 0
  for _ = 1, 4 do
    local hit, point, _, distance = physics.raycast(start, direction, REACH)
    if not hit then
      return nil
    end
    local body = world.get(hit, "RigidBody")
    if body and body.motion == "dynamic" then
      return hit, point, before + distance
    end
    before = before + distance + 0.01
    start = add(point, direction, 0.01)
  end
end

-- Where the mouse is on the plane that it drags on.
function Bench:onPlane(from, direction)
  local along = dot(direction, self.plane.normal)
  if math.abs(along) < 1e-3 then
    return nil
  end
  local t = dot(add(self.plane.point, from, -1), self.plane.normal) / along
  return t > 0 and t < REACH and add(from, direction, t) or nil
end

-- Water is dragged across; a tank is dragged through at its middle, where
-- there is as much liquid in front as behind.
local function planeIn(liquid, point, direction)
  if world.has(liquid, "Water") then
    return {point = add(point, {x = 0, y = -0.08, z = 0}, 1), normal = {x = 0, y = 1, z = 0}}
  end
  return {point = fluid.shape(liquid).center, normal = direction}
end

function Bench:letGo()
  if self.pressing then
    world.destroy(self.held)
  end
  self.held, self.pressing, self.stirred, self.plane = nil, false, nil, nil
end

function Bench:grab(from, direction)
  local liquid, point, distance = fluid.raycast(from, direction, REACH)
  local thing, at, before = draggable(from, direction)
  if thing and self.tool ~= "drain" and (not liquid or before < distance + 0.3) then
    self.held = thing
    self.plane = {point = at, normal = direction}
    self.offset = add(world.get(thing, "Transform3D").position, at, -1)
  elseif not liquid then
    return
  elseif self.tool == "press" then
    self.plane = planeIn(liquid, point, direction)
    local place = self:onPlane(from, direction)
    if place then
      -- It starts above the liquid, and goes in.
      place.y = math.max(place.y, fluid.shape(liquid).highest + 0.35)
      self.held = world.spawnPrefab("prefabs/press_ball.json", place)
      self.pressing = true
      self.offset = {x = 0, y = 0, z = 0}
    end
  elseif self.tool == "stir" then
    self.plane = planeIn(liquid, point, direction)
  elseif self.tool == "blast" then
    fluid.burst(add(point, direction, 0.2), RADIUS.blast, 6)
  elseif self.tool == "drop" then
    self.dropped = (self.dropped or 0) % #DROPS + 1
    point.y = point.y + 1.2
    world.spawnPrefab(DROPS[self.dropped], point)
  end
end

function Bench:useMouse(dt)
  local x, y = input.mouse()
  local from, direction = camera.ray(x, y)
  if input.released("use") then
    self:letGo()
  end
  if self.held and not world.alive(self.held) then
    self:letGo()
  end
  if input.pressed("use") then
    self:grab(from, direction)
  end

  local place = self.plane and self:onPlane(from, direction)
  if self.held and place then
    local at = world.get(self.held, "Transform3D").position
    local way = add(add(place, self.offset, 1), at, -1)
    world.set(self.held, "RigidBody", {velocity = limit(add({x = 0, y = 0, z = 0}, way, HOLD), FASTEST)})
  elseif self.tool == "stir" and place then
    if self.stirred and dt > 0 then
      local speed = limit(add({x = 0, y = 0, z = 0}, add(place, self.stirred, -1), 1 / dt), FASTEST)
      fluid.push(place, RADIUS.stir, add({x = 0, y = 0, z = 0}, speed, 0.3))
    end
    self.stirred = place
  end

  local liquid, point = fluid.raycast(from, direction, REACH)
  if liquid and dt > 0 and input.down("use") and not self.held then
    if self.tool == "pour" then
      local above = {x = point.x, y = point.y + 0.6, z = point.z}
      -- Liquid of particles comes in whole ones, so it saves up for a few.
      self.saved = (self.saved or 0) + POUR * dt
      if self.saved > 0.02 then
        self.expected = self.expected + fluid.add(liquid, above, self.saved, {x = 0, y = -2, z = 0})
        self.saved = 0
      end
    elseif self.tool == "drain" then
      self.expected = self.expected - fluid.remove(liquid, point, RADIUS.drain)
    end
  end

  local size = RADIUS[self.tool]
  local shown = place or point
  if size and shown and not ui.pointerOver() then
    world.set(world.find("target"), "Transform3D",
              {position = shown, scale = {x = size, y = size, z = size}})
  else
    world.set(world.find("target"), "Transform3D", {position = HIDDEN})
  end

  if input.down("look") then
    local dx, dy = input.mouseDelta()
    local eye = world.find("camera")
    local rig = world.get(eye, "OrbitCamera")
    world.set(eye, "OrbitCamera", {
      yaw = rig.yaw - dx * 0.006,
      pitch = math.max(0.02, math.min(1.5, rig.pitch + dy * 0.006)),
    })
  end
end

-- --- Readings ----------------------------------------------------------------------------

function Bench:measure()
  local tank, pool = fluid.shape(self.tank), fluid.shape(self.pool)
  local total = fluid.volume()
  self.expected = self.expected or total
  ui.setRml(self.entity, "tank", string.format(
    "%.3f m³ in %d particles<br/>top at %.2f m<br/>fastest %.1f m/s, average %.2f",
    tank.volume, tank.particles, tank.highest, tank.topSpeed, tank.averageSpeed))
  ui.setRml(self.entity, "pool", string.format(
    "%.3f m³<br/>high %.2f m, low %.2f m<br/>fastest %.1f m/s, average %.2f",
    pool.volume, pool.highest, pool.lowest, pool.topSpeed, pool.averageSpeed))
  -- Whatever a liquid does, there should be as much of it as before.
  local lost = self.expected > 0 and 100 * (total - self.expected) / self.expected or 0
  ui.setText(self.entity, "total", string.format("%.3f m³, off by %.2f%%", total, lost))
  table.insert(self.history, {tank = tank.highest, high = pool.highest, low = pool.lowest})
  if #self.history > HISTORY then
    table.remove(self.history, 1)
  end
end

-- The highest points of both liquids and the lowest of the pool's surface, over time.
function Bench:drawGraph()
  local most = 1
  for _, h in ipairs(self.history) do
    most = math.max(most, h.tank, h.high)
  end
  local w, h = ui.size()
  local width, height = GRAPH.x, GRAPH.y
  local left, bottom = w - 27 - width, h - 26
  ui.rect(left - 12, bottom - height - 34, width + 24, height + 46, PANEL)
  ui.text(left, bottom - height - 28, string.format("Tank top, pool high and low: 0 to %.1f m", most),
          {size = 13, color = TITLE})
  local function mark(i, value, color)
    ui.rect(left + (i - 1) * width / HISTORY, bottom - value / most * height, 2.5, 2, color)
  end
  for i, at in ipairs(self.history) do
    mark(i, at.tank, TANK_TOP)
    mark(i, at.low, LOW)
    mark(i, at.high, HIGH)
  end
end

function Bench:update(dt)
  if input.pressed("quit") then
    game.quit()
  end
  for _, what in ipairs({"press", "stir", "blast", "pour", "drain", "drop", "liquid", "dam", "tilt",
                         "bed", "swell", "slow", "pause", "reset"}) do
    if input.pressed(what) then
      self:act(what)
    end
  end
  if dt > 0 then
    self.lift.dam = toward(self.lift.dam, self.damOpen and DAM_LIFT or 0, 8 * dt)
    self.lift.bed = toward(self.lift.bed, self.bedUp and BED_LIFT or 0, 0.5 * dt)
    -- It takes a swing to start and to stop. A tank that snaps level throws its liquid.
    self.sway = toward(self.sway, self.rocking and 1 or 0, dt / ROCK_TIME)
    self.phase = self.sway > 0 and self.phase + dt or 0
    self:place()
  end
  self.steps = self.steps + 1
  if self.steps > 1 then -- the liquids of new prefabs are there from the second step on
    self:useMouse(dt)
    if dt > 0 and self.steps % EVERY == 2 then
      self:measure()
    end
  end
  self:drawGraph()
end

return Bench
