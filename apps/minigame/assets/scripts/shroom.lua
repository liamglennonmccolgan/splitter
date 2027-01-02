-- A mushroom (ShroomAI.cs): walks after the rat and throws a dart ahead of it every second.
local Shroom = {}

local DART_SPEED = 15
local DART_INTERVAL = 1
local LOOK_INTERVAL = 1             -- seconds between looking where the rat is
local TURN_SPEED = math.rad(120)    -- radians per second
local UP = {x = 0, y = 1, z = 0}

function Shroom:start()
  self.dartTimer, self.lookTimer = 0, 0
  for _, child in ipairs(world.children(self.entity)) do
    if world.name(child) == "aim" then self.aim = child end
  end
end

function Shroom:update(dt)
  self:turn(dt)
  self.lookTimer = self.lookTimer + dt
  if self.lookTimer >= LOOK_INTERVAL then
    self.lookTimer = 0
    local rat = world.find("player")
    if rat then nav.setDestination(self.entity, world.get(rat, "Transform3D").position) end
  end
  self.dartTimer = self.dartTimer + dt
  if self.dartTimer >= DART_INTERVAL then
    self.dartTimer = self.dartTimer - DART_INTERVAL
    self:throwDart()
  end
end

-- Turns toward where it walks. NavAgent.faceMovement would do it at once, and the rat could
-- not dodge by running around it.
function Shroom:turn(dt)
  local v = world.get(self.entity, "NavAgent").velocity
  if v.x * v.x + v.z * v.z < 0.01 then return end
  local rotation = world.get(self.entity, "Transform3D").rotation
  local ahead = math3d.forward(rotation)
  local left = math.atan(ahead.z * v.x - ahead.x * v.z, ahead.x * v.x + ahead.z * v.z)
  local step = math.max(-TURN_SPEED * dt, math.min(TURN_SPEED * dt, left))
  world.set(self.entity, "Transform3D",
            {rotation = math3d.multiply(math3d.axisAngle(UP, step), rotation)})
end

function Shroom:throwDart()
  local aim = world.get(self.aim, "Transform3D")
  local ahead = math3d.forward(aim.rotation)
  local dart = world.spawnPrefab("prefabs/dart.json", aim.position)
  world.set(dart, "Transform3D", {rotation = aim.rotation})
  world.set(dart, "RigidBody", {velocity = {
    x = ahead.x * DART_SPEED, y = ahead.y * DART_SPEED, z = ahead.z * DART_SPEED}})
end

return Shroom
