-- A city at dusk seen from a moving camera: many still objects in many materials, and
-- street lamps, some of which cast shadows.
local City = {}

local BLOCKS = 400       -- each has a tower, ledges, and things in the street
local LAMPS = 96
local MATERIALS = 24

function City:start()
  math.randomseed(4)
  local blocks = stress.count(BLOCKS)
  local side = math.max(1, math.ceil(math.sqrt(blocks)))
  self.extent = side * 14 / 2
  local function box(name, mesh, position, scale, m, extra)
    local e = world.spawn(name)
    local shade = 0.35 + 0.5 * (m % 7) / 7
    local look = extra or {}
    look.mesh = mesh
    look.color = {r = shade, g = shade * (0.8 + 0.2 * (m % 3) / 3), b = shade * 0.85, a = 1}
    look.roughness = 0.3 + 0.7 * (m % 5) / 5
    look.metallic = m % 4 == 0 and 0.8 or 0
    look.normalMap = m % 2 == 0 and "textures/tiles_normal.png" or ""
    look.metallicRoughnessMap = m % 6 == 0 and "textures/tiles_orm.png" or ""
    world.set(e, "Transform3D", {position = position, scale = scale})
    world.set(e, "MeshRenderer", look)
    return e
  end
  for b = 0, blocks - 1 do
    local x = (b % side) * 14 - self.extent
    local z = (b // side) * 14 - self.extent
    local h = 6 + math.random() * 26
    local m = math.random(0, MATERIALS - 1)
    world.set(box("tower", "cube", {x = x, y = h / 2, z = z}, {x = 8, y = h, z = 8}, m),
              "Collider", {})
    for i = 1, 14 do
      box("ledge", "cube", {x = x, y = h * i / 15, z = z}, {x = 8.4, y = 0.2, z = 8.4}, m + 1)
    end
    for i = 1, 15 do
      box("clutter", i % 3 == 0 and "cylinder" or i % 3 == 1 and "sphere" or "cube",
          {x = x + 5 + math.random() * 4, y = 0.4, z = z + math.random() * 14 - 7},
          {x = 0.8, y = 0.8, z = 0.8}, math.random(0, MATERIALS - 1))
    end
  end
  for i = 1, stress.count(LAMPS) do
    local lamp = world.spawn("lamp")
    world.set(lamp, "Transform3D", {position = {x = (math.random(0, side - 1) + 0.5) * 14 - self.extent,
      y = 5, z = (math.random(0, side - 1) + 0.5) * 14 - self.extent}})
    world.set(lamp, "PointLight", {range = 16, intensity = 12, shadows = i % 8 == 0,
      color = {r = 1, g = 0.8, b = 0.5, a = 1}})
  end
  world.set(world.find("sun"), "DirectionalLight", {intensity = 0.8,
    color = {r = 1, g = 0.7, b = 0.5, a = 1}})
  self.camera, self.time = world.find("camera"), 0
end

function City:update(dt)
  self.time = self.time + dt
  local a = self.time * 0.15
  world.set(self.camera, "Transform3D", {
    position = {x = math.cos(a) * self.extent * 0.6, y = 40, z = math.sin(a) * self.extent * 0.6},
    rotation = math3d.euler(-0.4, -a, 0)})
end

return City
