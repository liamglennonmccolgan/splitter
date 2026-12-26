-- Rain, explosions all the time, and smoking wrecks: everything here is particles.
local Storm = {}

local WRECKS = 60
local BLASTS_PER_SECOND = 20

function Storm:start()
  math.randomseed(6)
  for _ = 1, stress.count(WRECKS) do
    local wreck = world.spawn("wreck")
    world.set(wreck, "Transform3D", {position = {x = math.random() * 60 - 30, y = 0.5,
      z = math.random() * 50 - 30}})
    world.set(wreck, "MeshRenderer", {color = {r = 0.2, g = 0.2, b = 0.2, a = 1}})
    world.set(wreck, "Collider", {})
    world.set(wreck, "ParticleEmitter", {effect = "effects/wreck_smoke.particles.json"})
  end
  local rain = world.spawn("rain")
  world.set(rain, "Transform3D", {position = {x = 0, y = 16, z = 10}})
  world.set(rain, "ParticleEmitter", {effect = "effects/rain.particles.json"})
  self.owed = 0
end

function Storm:update(dt)
  self.owed = self.owed + stress.count(BLASTS_PER_SECOND) * dt
  while self.owed >= 1 do
    self.owed = self.owed - 1
    local at = {x = math.random() * 50 - 25, y = 0.2, z = math.random() * 40 - 25}
    particles.spawn("effects/explosion_fire.particles.json", at)
    particles.spawn("effects/explosion_smoke.particles.json", at)
    particles.spawn("effects/sparks.particles.json", at)
  end
end

return Storm
