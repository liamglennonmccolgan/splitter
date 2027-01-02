-- The player (RatControl.cs): drives like a tank, picks up rocks, and throws them.
local shared = require("scripts/shared.lua")

local Rat = {}

local SPEED = 10                    -- meters per second
local HANDLING = math.rad(200)      -- radians per second
local THROW_SPEED = 50
local UP = {x = 0, y = 1, z = 0}

-- Eases a key's push in and out over a third of a second, and starts over when it turns
-- around, as Unity's Input.GetAxis does.
local function ease(value, target, dt)
  if value * target < 0 then value = 0 end
  local change = target - value
  return value + math.max(-3 * dt, math.min(3 * dt, change))
end

function Rat:start()
  self.forward, self.turn = 0, 0
  for _, child in ipairs(world.children(self.entity)) do
    if world.name(child) == "nose" then self.nose = child end
  end
end

function Rat:update(dt)
  if shared.over then return end
  self.forward = ease(self.forward, input.axis("back", "forward"), dt)
  self.turn = ease(self.turn, input.axis("right", "left"), dt)
  local t = world.get(self.entity, "Transform3D")
  local ahead = math3d.forward(t.rotation)
  local p, step = t.position, self.forward * SPEED * dt
  world.set(self.entity, "Transform3D", {
    position = {x = p.x + ahead.x * step, y = p.y + ahead.y * step, z = p.z + ahead.z * step},
    rotation = math3d.multiply(math3d.axisAngle(UP, self.turn * HANDLING * dt), t.rotation)
  })
  if shared.rocks > 0 and input.pressed("throw") then self:throw() end
end

function Rat:throw()
  world.updateTransforms() -- the nose moved with the rat just now
  local nose = world.get(self.nose, "Transform3D")
  local ahead = math3d.forward(nose.rotation)
  local rock = world.spawnPrefab("prefabs/missile.json", nose.position)
  world.set(rock, "Transform3D", {rotation = nose.rotation})
  world.set(rock, "RigidBody", {velocity = {
    x = ahead.x * THROW_SPEED, y = ahead.y * THROW_SPEED, z = ahead.z * THROW_SPEED}})
  shared.rocks = shared.rocks - 1
end

function Rat:onContact(other)
  if world.name(other) == "rock" then
    shared.rocks = shared.rocks + 1
    world.destroy(other)
  end
end

return Rat
