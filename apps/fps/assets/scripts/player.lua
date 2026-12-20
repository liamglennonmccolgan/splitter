-- Walking, sprinting, and jumping live in the C++ FpsController; this script
-- adds the rest of the game: shooting, the crosshair, and restart and quit.
local Player = {}

local SHOT_RANGE = 60   -- meters
local SHOT_PUSH = 40    -- newton-seconds (a 10 kg crate flies off at 4 m/s)
local FALL_LIMIT = -10  -- below this height, go back to the start
local BLAST_RADIUS = 4  -- meters an exploding barrel reaches
local BLAST_PUSH = 120  -- newton-seconds at the barrel, falling to 0 at the edge

local WHITE = {r = 1, g = 1, b = 1, a = 0.85}

function Player:start()
  self.spawn = world.get(self.entity, "Transform3D").position
  self.camera = world.find("camera")
  self.hits = 0
  input.captureMouse(true)
end

function Player:shoot()
  local view = world.get(self.camera, "Transform3D")
  local dir = math3d.forward(view.rotation)
  audio.play("sounds/shot.wav", 0.4)
  local hit, point, normal = physics.raycast(view.position, dir, SHOT_RANGE, self.entity)
  if not hit then
    return
  end
  if world.name(hit) == "barrel" then
    self:explode(hit)
    return
  end
  local body = world.get(hit, "RigidBody")
  if body and body.motion == "dynamic" then
    physics.impulse(hit, {x = dir.x * SHOT_PUSH, y = dir.y * SHOT_PUSH, z = dir.z * SHOT_PUSH}, point)
    self.hits = self.hits + 1
  end
  -- Sparks and a puff of dust where the shot landed, thrown off the surface.
  particles.spawn("effects/impact_sparks.particles.json", point, normal)
  particles.spawn("effects/impact_dust.particles.json", point, normal)
end

-- A barrel goes up in fire, smoke, and burning debris, and throws what is near.
function Player:explode(barrel)
  local at = world.get(barrel, "Transform3D").position
  world.destroy(barrel)
  audio.play("sounds/shot.wav", 1.0)
  particles.spawn("effects/explosion_fire.particles.json", at)
  particles.spawn("effects/explosion_smoke.particles.json", at)
  particles.spawn("effects/explosion_debris.particles.json", at)
  for _, e in ipairs(physics.overlap(at, BLAST_RADIUS)) do
    local body = world.get(e, "RigidBody")
    if body and body.motion == "dynamic" then
      local p = world.get(e, "Transform3D").position
      local d = {x = p.x - at.x, y = p.y - at.y + 0.5, z = p.z - at.z}
      local len = math.max(math.sqrt(d.x * d.x + d.y * d.y + d.z * d.z), 0.1)
      local push = BLAST_PUSH * (1 - math.min(len / BLAST_RADIUS, 1))
      physics.impulse(e, {x = d.x / len * push, y = d.y / len * push, z = d.z / len * push})
    end
  end
end

function Player:update(dt)
  if input.pressed("fire") then
    input.captureMouse(true)
    self:shoot()
  end
  if input.pressed("release") then
    input.captureMouse(false)
  end

  if world.get(self.entity, "Transform3D").position.y < FALL_LIMIT then
    world.set(self.entity, "Transform3D", {position = self.spawn})
  end
  if input.pressed("restart") then
    scene.load(scene.current())
  end
  if input.pressed("quit") then
    game.quit()
  end

  -- Crosshair.
  local w, h = ui.size()
  ui.rect(w / 2 - 1, h / 2 - 9, 2, 18, WHITE)
  ui.rect(w / 2 - 9, h / 2 - 1, 18, 2, WHITE)
end

return Player
