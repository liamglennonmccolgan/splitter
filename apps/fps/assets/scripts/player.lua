-- Walking, sprinting, and jumping live in the C++ FpsController; this script
-- adds the rest of the game: shooting, the crosshair, and restart and quit.
local Player = {}

local SHOT_RANGE = 60   -- meters
local SHOT_PUSH = 40    -- newton-seconds (a 10 kg crate flies off at 4 m/s)
local FALL_LIMIT = -10  -- below this height, go back to the start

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
  local hit, point = physics.raycast(view.position, dir, SHOT_RANGE, self.entity)
  if not hit then
    return
  end
  local body = world.get(hit, "RigidBody")
  if body and body.motion == "dynamic" then
    physics.impulse(hit, {x = dir.x * SHOT_PUSH, y = dir.y * SHOT_PUSH, z = dir.z * SHOT_PUSH}, point)
    self.hits = self.hits + 1
  end
  -- A short-lived spark where the shot landed.
  local spark = world.spawn("spark")
  world.set(spark, "Transform3D", {position = point, scale = {x = 0.1, y = 0.1, z = 0.1}})
  world.set(spark, "MeshRenderer",
            {mesh = "sphere", unlit = true, castShadows = false, color = {r = 1, g = 0.85, b = 0.3, a = 1}})
  world.set(spark, "Script", {path = "scripts/spark.lua"})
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
