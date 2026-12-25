-- Villagers stroll around their home: pause, pick a random walkable spot
-- nearby, walk there, repeat. Their NavAgents steer around each other and the hero.
local Villager = {}

local ROAM_RADIUS = 6   -- meters from home
local MIN_PAUSE = 1     -- seconds
local MAX_PAUSE = 4
local WAVE_CHANCE = 0.25 -- of waving when they set off or stop

function Villager:start()
  self.walking = false
  self.home = world.get(self.entity, "Transform3D").position
  self.pause = math.random() * MAX_PAUSE
  anim.set(self.entity, "blinkRate", 0.7 + math.random() * 0.6) -- so they don't blink together
end

function Villager:update(dt)
  local walking = world.get(self.entity, "NavAgent").moving
  if walking ~= self.walking and math.random() < WAVE_CHANCE then
    anim.trigger(self.entity, "wave") -- their animation graph walks and idles on its own
  end
  self.walking = walking
  if walking then
    return
  end
  self.pause = self.pause - dt
  if self.pause <= 0 then
    local spot = nav.randomPoint(self.home, ROAM_RADIUS)
    if spot then
      nav.setDestination(self.entity, spot)
    end
    self.pause = MIN_PAUSE + math.random() * (MAX_PAUSE - MIN_PAUSE)
  end
end

return Villager
