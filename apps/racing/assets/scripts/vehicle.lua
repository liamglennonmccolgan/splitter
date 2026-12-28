-- The truck, ported from the kit's vehicle.gd. What drives is a ball that rolls along the track:
-- steering turns the truck, and the ball is spun toward where the truck points. The truck itself
-- is only a picture that sits on the ball and leans, bounces, and skids.
local shared = require("scripts/shared.lua")

local Vehicle = {}

local UP = {x = 0, y = 1, z = 0}
local DOWN = {x = 0, y = -1, z = 0}
local GROUND_REACH = 0.7    -- meters from the ball's center to look for ground below it
local RIDE_HEIGHT = 0.65    -- from the truck's origin up to the ball's center
local BODY_HEIGHT = 0.2

local function clamp(x, low, high) return math.max(low, math.min(high, x)) end
local function lerp(a, b, t) return a + (b - a) * t end
local function remap(x, a, b, c, d) return c + (x - a) / (b - a) * (d - c) end
local function sign(x) return x > 0 and 1 or x < 0 and -1 or 0 end
local function length(v) return math.sqrt(v.x * v.x + v.y * v.y + v.z * v.z) end
local function volume(decibels) return 10 ^ (decibels / 20) end

function Vehicle:start()
  self.truck = world.find("truck")
  self.parts = {}
  for _, child in ipairs(world.children(self.truck)) do
    self.parts[world.name(child)] = child
  end
  self.steer, self.throttle = 0, 0
  self.speed, self.turning, self.acceleration = 0, 0, 0
  self.grounded = false
  self.lean, self.pitch, self.bodyY = 0, 0, BODY_HEIGHT
  self.wheelSpin, self.wheelTurn = 0, 0
  self.engineDb, self.enginePitch = -15, 0.5
  self.skidDb, self.skidPitch = -80, 1
  self.place = world.get(self.truck, "Transform3D").position
  self.velocity = {x = 0, y = 0, z = 0}
end

function Vehicle:update(dt)
  if input.pressed("quit") then game.quit() end
  local ball = world.get(self.entity, "Transform3D").position
  local rotation = world.get(self.truck, "Transform3D").rotation
  local ground, _, normal = physics.raycast(ball, DOWN, GROUND_REACH, self.entity)

  -- No steering or throttle in the air: the last ones hold.
  if ground then
    self.steer = input.axis("left", "right")
    self.throttle = input.axis("back", "forward")
  end
  local axle = math3d.rotate(rotation, {x = 1, y = 0, z = 0})
  local spin = world.get(self.entity, "RigidBody").angularVelocity
  local push = self.speed * 100 * dt
  spin = {x = spin.x + axle.x * push, y = spin.y + axle.y * push, z = spin.z + axle.z * push}
  world.set(self.entity, "RigidBody", {angularVelocity = spin})

  -- Steering works the other way around in reverse, and is stronger at speed.
  local direction = sign(self.speed)
  if direction == 0 then
    direction = math.abs(self.throttle) > 0.1 and sign(self.throttle) or 1
  end
  local grip = clamp(math.abs(self.speed), 0.2, 1)
  self.turning = lerp(self.turning, -self.steer * grip * 4 * direction, dt * 4)
  rotation = math3d.multiply(math3d.axisAngle(UP, self.turning * dt), rotation)

  if ground then
    if not self.grounded then -- just landed
      self.bodyY = 0.1
      self.throttle = 0
    end
    -- Stand up from the ground, a little more each step.
    local up = math3d.rotate(rotation, UP)
    if up.x * normal.x + up.y * normal.y + up.z * normal.z > 0.5 then
      local aligned = math3d.multiply(math3d.between(up, normal), rotation)
      rotation = math3d.slerp(rotation, aligned, 0.2)
    end
  end
  self.grounded = ground ~= nil

  local wanted = self.throttle
  if wanted < 0 and self.speed > 0.01 then
    self.speed = lerp(self.speed, 0, dt * 8) -- braking
  elseif wanted < 0 then
    self.speed = lerp(self.speed, wanted / 2, dt * 2)
  else
    self.speed = lerp(self.speed, wanted, dt * 6)
  end
  shared.speed = self.speed
  self.acceleration = lerp(self.acceleration,
                           self.speed + math.abs(length(spin) * self.speed) / 100, dt)

  local place = {x = ball.x, y = ball.y - RIDE_HEIGHT, z = ball.z}
  self.velocity = {x = (place.x - self.place.x) / dt, y = (place.y - self.place.y) / dt,
                   z = (place.z - self.place.z) / dt}
  self.place = place
  world.set(self.truck, "Transform3D", {position = place, rotation = rotation})

  self:showParts(dt)
  self:playEngine(dt)
  self:skid(dt)
end

function Vehicle:showParts(dt)
  self.lean = lerp(self.lean, -self.steer / 5 * self.speed, dt * 5)
  self.pitch = lerp(self.pitch, -(self.speed - self.acceleration) / 6, dt * 10)
  world.set(self.parts.body, "LocalTransform3D", {
    position = {x = 0, y = self.bodyY, z = 0}, rotation = math3d.euler(self.pitch, 0, self.lean)
  })
  self.bodyY = lerp(self.bodyY, BODY_HEIGHT, dt * 5)

  self.wheelSpin = (self.wheelSpin + self.acceleration) % (2 * math.pi)
  self.wheelTurn = lerp(self.wheelTurn, -self.steer / 1.5, dt * 10)
  local rolling = math3d.euler(self.wheelSpin, 0)
  local steered = math3d.euler(self.wheelSpin, self.wheelTurn)
  world.set(self.parts["wheel-back-left"], "LocalTransform3D", {rotation = rolling})
  world.set(self.parts["wheel-back-right"], "LocalTransform3D", {rotation = rolling})
  world.set(self.parts["wheel-front-left"], "LocalTransform3D", {rotation = steered})
  world.set(self.parts["wheel-front-right"], "LocalTransform3D", {rotation = steered})
end

function Vehicle:playEngine(dt)
  local fast, throttle = clamp(math.abs(self.speed), 0, 1), clamp(math.abs(self.throttle), 0, 1)
  self.engineDb = lerp(self.engineDb, remap(fast + throttle * 0.5, 0, 1.5, -15, -5), dt * 5)
  local pitch = remap(fast, 0, 1, 0.5, 3) + (throttle > 0.1 and 0.2 or 0)
  self.enginePitch = lerp(self.enginePitch, pitch, dt * 2)
  world.set(self.parts.engine, "AudioSource",
            {volume = volume(self.engineDb), pitch = self.enginePitch})
end

-- Smoke and squealing while the wheels turn faster than the truck moves, or it leans hard.
function Vehicle:skid(dt)
  local drift = math.abs(self.speed - self.acceleration) + math.abs(self.lean) * 2
  local skidding = drift > 0.25
  world.set(self.parts["smoke-left"], "ParticleEmitter", {playing = skidding})
  world.set(self.parts["smoke-right"], "ParticleEmitter", {playing = skidding})
  local wanted = skidding and remap(clamp(drift, 0.25, 2), 0.25, 2, -10, 0) or -80
  self.skidPitch = lerp(self.skidPitch, clamp(math.abs(self.speed), 1, 3), 0.1)
  self.skidDb = lerp(self.skidDb, wanted, dt * 10)
  world.set(self.parts.skid, "AudioSource", {volume = volume(self.skidDb), pitch = self.skidPitch})
end

-- The ball ran into something: louder the harder the truck was going forward.
function Vehicle:onContact()
  if self.impact and audio.playing(self.impact) then return end
  local ahead = math3d.rotate(world.get(self.truck, "Transform3D").rotation, {x = 0, y = 0, z = 1})
  local v = self.velocity
  local hit = math.abs(v.x * ahead.x + v.y * ahead.y + v.z * ahead.z)
  self.impact = audio.play("audio/impact.ogg", {
    volume = volume(clamp(remap(hit, 0, 6, -20, 0), -20, 0)), source = self.place, minDistance = 10
  })
end

return Vehicle
