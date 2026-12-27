-- The player's hand: spawns the army, turns mouse drags into selections and
-- right clicks into move orders, and draws the selection box and health-bar
-- style markers over selected units. Units themselves have no scripts; the
-- RTS kit (rts.*) and their NavAgents do the work.
-- On touch screens one finger drags the box, and a tap on the ground is an order
-- when units are selected; two fingers move, zoom, and turn the camera.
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

-- Multiplayer gameplay uses integer cells. Camera, picking and interpolation
-- are local presentation and never feed back into the shared simulation.
local STRIDE = 103
local DIRECTIONS = {-STRIDE, -1, 1, STRIDE, -STRIDE-1, -STRIDE+1, STRIDE-1, STRIDE+1}
local function passable(open, here, delta)
  if not open[here + delta] then return false end
  if math.abs(delta) == 1 or math.abs(delta) == STRIDE then return true end
  local vertical = delta < 0 and -STRIDE or STRIDE
  return open[here + vertical] and open[here + delta - vertical]
end
local STEPS = 12 -- one metre per turn, five turns a second at 60 Hz
local function cell(x, z) return (z + 50) * STRIDE + x + 50 end
local function coords(id) return id % STRIDE - 50, id // STRIDE - 50 end
local function rounded(v) return math.floor(v + 0.5) end

function Commander:buildField()
  self.open = {}
  for z = -49, 49 do
    for x = -49, 49 do self.open[cell(x, z)] = true end
  end
  -- Conservative footprints for the rotated rocks and the axis-aligned ridge.
  for _, e in ipairs(world.each("Collider")) do
    local name = world.name(e)
    if name == "rock" or name == "ridge" then
      local t = world.get(e, "Transform3D")
      local x, z = rounded(t.position.x), rounded(t.position.z)
      local dx, dz = math.ceil(t.scale.x / 2), math.ceil(t.scale.z / 2)
      if name == "rock" then
        dx = math.ceil((t.scale.x + t.scale.z) / 2)
        dz = dx
      end
      for j = z-dz, z+dz do
        for i = x-dx, x+dx do self.open[cell(i, j)] = nil end
      end
    end
  end
  self.mapChecksum = 17
  for id = 1, cell(49,49) do
    self.mapChecksum = (self.mapChecksum * 31 + (self.open[id] and 1 or 0)) % 2147483647
  end
end

-- One reverse breadth-first search per order, shared by every selected unit.
local function distances(open, goal)
  local queue, cost = {goal}, {[goal] = 0}
  local head = 1
  while head <= #queue do
    local here = queue[head]
    head = head + 1
    for _, delta in ipairs(DIRECTIONS) do
      local nextCell = here + delta
      if not cost[nextCell] and passable(open, here, delta) then
        cost[nextCell] = cost[here] + 1
        queue[#queue+1] = nextCell
      end
    end
  end
  return cost
end

function Commander:queueOrder(point)
  local mask, any = {}, false
  for _, u in ipairs(self.armies[self.team]) do
    local selected = world.get(u.entity, "Selectable").selected
    mask[#mask+1] = selected and "1" or "0"
    any = any or selected
  end
  if not any or #self.orders >= 8 then return false end
  local goal = point and cell(rounded(point.x), rounded(point.z)) or 0
  if goal ~= 0 and not self.open[goal] then return false end
  self.orders[#self.orders+1] = {units = table.concat(mask), goal = goal}
  return true
end

function Commander:applyOrders(team, orders)
  if type(orders) ~= "table" then return end
  local squad = self.armies[team]
  for n = 1, 8 do
    local order = orders[n]
    if type(order) ~= "table" or type(order.units) ~= "string" or
       #order.units ~= #squad or type(order.goal) ~= "number" or
       (order.goal ~= 0 and not self.open[order.goal]) then break end
    local goal = math.tointeger(order.goal)
    local cost = goal ~= 0 and distances(self.open, goal) or nil
    for i, u in ipairs(squad) do
      if order.units:sub(i,i) == "1" then u.goal, u.cost = goal, cost end
    end
  end
end

function Commander:checksum()
  local sum = self.mapChecksum
  for _, u in ipairs(self.units) do
    sum = (sum * 65599 + u.cell) % 2147483647
    sum = (sum * 65599 + u.goal) % 2147483647
  end
  return sum
end

function Commander:advance()
  -- Reserve occupied cells, then move front ranks first. A stable spawn
  -- index breaks ties everywhere, including simultaneous opposing orders.
  local occupied, moving = {}, {}
  for _, u in ipairs(self.units) do
    occupied[u.cell] = true
    u.previous = u.cell
    if u.cost and u.cost[u.cell] then moving[#moving+1] = u end
  end
  table.sort(moving, function(a,b)
    local da, db = a.cost[a.cell], b.cost[b.cell]
    return da < db or (da == db and a.index < b.index)
  end)
  local crossings = {}
  for _, u in ipairs(moving) do
    local best, score
    local gx, gz = coords(u.goal)
    local cx, cz = coords(u.cell)
    local current = (cx-gx)*(cx-gx) + (cz-gz)*(cz-gz)
    for _, delta in ipairs(DIRECTIONS) do
      local nextCell = u.cell + delta
      -- A diagonal and its opposite share the same doubled midpoint.
      if not occupied[nextCell] and not crossings[u.cell + nextCell] and
         passable(self.open, u.cell, delta) and u.cost[nextCell] <= u.cost[u.cell] then
        local x, z = coords(nextCell)
        local d = (x-gx)*(x-gx) + (z-gz)*(z-gz)
        -- A blocked front rank may slide sideways on the same distance
        -- contour if it gets closer to the target. Strict progress avoids loops.
        local downhill = u.cost[nextCell] < u.cost[u.cell]
        local rank = downhill and d or d + 20000
        if (downhill or d < current) and (not score or rank < score) then
          best, score = nextCell, rank
        end
      end
    end
    if best then
      crossings[u.cell + best] = true
      occupied[u.cell], occupied[best] = nil, true
      u.cell = best
    end
  end
end

function Commander:lockstep()
  local turn, status = net.turn()
  if status == "open" and net.submitTurn(self.orders, self:checksum()) then
    self.orders = {}
  end
  if self.phase == STEPS then
    local blue, green = net.takeTurn()
    if blue ~= nil then
      self:applyOrders("blue", blue)
      self:applyOrders("green", green)
      self:advance()
      self.phase = 0
    end
  end
  if self.phase < STEPS then
    self.phase = self.phase + 1
    local t = self.phase / STEPS
    for _, u in ipairs(self.units) do
      if u.cell ~= u.previous then
        local x, z = coords(u.previous)
        local tx, tz = coords(u.cell)
        world.set(u.entity, "Transform3D", {position = {x = x+(tx-x)*t, y = 0, z = z+(tz-z)*t}})
      end
    end
  end
  if status == "submitted" or status == "open" then
    status = "turn " .. math.floor(turn) .. (self.phase == STEPS and " / waiting" or "")
  end
  ui.text(16, 16, self.team .. " / " .. status, {size = 18})
end

function Commander:spawnSquad(squad, team)
  local columns = math.ceil(math.sqrt(squad.count))
  for i = 0, squad.count - 1 do
    local row, column = i // columns, i % columns
    local unit = world.spawn("unit")
    world.set(unit, "Transform3D", {
      position = {x = squad.center.x + (column - columns / 2) * SPACING, y = 0,
                  z = squad.center.z + (row - columns / 2) * SPACING},
      scale = {x = 0.4, y = 0.45, z = 0.4}})
    world.set(unit, "MeshRenderer", {mesh = "capsule", color = squad.color, offset = {x = 0, y = 1, z = 0}})
    if self.online then
      local x, z = squad.center.x + column - columns // 2, squad.center.z + row - columns // 2
      local u = {entity = unit, cell = cell(x,z), goal = 0, index = #self.units + 1}
      self.units[u.index] = u
      local army = self.armies[team]
      army[#army+1] = u
      world.set(unit, "Transform3D", {position = {x = x, y = 0, z = z}})
    else
      world.set(unit, "NavAgent", {radius = 0.4, height = 0.9, speed = SPEED})
    end
    world.set(unit, "Selectable", {team = team, radius = 0.5, height = 0.45})
    -- Dust kicked up per meter marched (nothing while standing still).
    world.set(unit, "ParticleEmitter", {effect = "effects/march_dust.particles.json"})
  end
end

function Commander:start()
  self.online = net.role() ~= "offline"
  self.team = "player"
  if self.online then
    self.team = net.role() == "server" and "blue" or "green"
    self.orders, self.units, self.armies = {}, {}, {blue = {}, green = {}}
    self.phase = STEPS
    self:buildField()
  end
  for i, squad in ipairs(SQUADS) do
    self:spawnSquad(squad, self.online and (i == 1 and "blue" or "green") or "player")
  end
  self.marker = world.find("marker")
  self.markerTime = 0
end

function Commander:order()
  local mx, my = input.mouse()
  local origin, direction = camera.ray(mx, my)
  local hit, point = physics.raycast(origin, direction, ORDER_RANGE)
  if not hit then return end
  if (self.online and self:queueOrder(point)) or (not self.online and rts.move(point) > 0) then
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
    if input.released("select") and input.device() == "touch" and w <= 3 and h <= 3
       and #rts.selected(self.team) > 0 and not rts.unitAt(mx, my, self.team) then
      self:order()
      self.dragFrom = nil
    elseif input.released("select") then
      rts.select(self.dragFrom.x, self.dragFrom.y, mx, my, input.down("addToSelection"), self.team)
      self.dragFrom = nil
    end
  end
  if input.pressed("order") then
    self:order()
  end
  if input.pressed("stop") then
    if self.online then self:queueOrder(nil) else rts.stop() end
  end
  if self.online then self:lockstep() end

  -- A small bar over each selected unit.
  for _, unit in ipairs(rts.selected(self.team)) do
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

  if not self.online and input.pressed("restart") then
    scene.load(scene.current())
  end
  if input.pressed("quit") then
    game.quit()
  end
end

return Commander
