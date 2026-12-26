-- Two armies walk through each other between rocks, over and over: crowd steering,
-- pathfinding, and thousands of small entities made of a parent and a child.
local Battle = {}

local UNITS = 1500
local SPACING = 1.4
local ARMIES = {
  {z = 35, color = {r = 0.25, g = 0.45, b = 0.9, a = 1}},
  {z = -35, color = {r = 0.85, g = 0.3, b = 0.2, a = 1}},
}

function Battle:start()
  math.randomseed(1)
  for _ = 1, 40 do
    local rock = world.spawn("rock")
    local size = 1.5 + math.random() * 3
    world.set(rock, "Transform3D", {
      position = {x = math.random() * 100 - 50, y = size / 2, z = math.random() * 30 - 15},
      rotation = math3d.euler(0, math.random() * 6, 0), scale = {x = size, y = size, z = size}})
    world.set(rock, "MeshRenderer", {color = {r = 0.55, g = 0.53, b = 0.5, a = 1}})
    world.set(rock, "Collider", {})
  end
  self.units = {}
  local each = stress.count(UNITS) // 2
  local columns = math.max(1, math.ceil(math.sqrt(each * 2.5)))
  for side, army in ipairs(ARMIES) do
    for i = 0, each - 1 do
      local place = {x = (i % columns - columns / 2) * SPACING, y = 0,
                     z = army.z + (i // columns) * SPACING * (side == 1 and 1 or -1)}
      local unit = world.spawnPrefab("prefabs/soldier.json", place)
      world.set(unit, "MeshRenderer", {color = army.color})
      self.units[#self.units + 1] = {entity = unit, home = place}
    end
  end
  self.time, self.over = 0, false
end

function Battle:update(dt)
  -- A new order every eight seconds: across the field, then back.
  self.time = self.time - dt
  if self.time > 0 then return end
  self.time = 8
  self.over = not self.over
  for _, unit in ipairs(self.units) do
    local home = unit.home
    nav.setDestination(unit.entity, {x = home.x, y = 0, z = self.over and -home.z or home.z})
  end
end

return Battle
