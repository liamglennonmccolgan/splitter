-- Villagers stroll around their home: pause, pick a random walkable spot
-- nearby, walk there, repeat. Their NavAgents steer around each other and the hero.
local Villager = {}

local ROAM_RADIUS = 6   -- meters from home
local MIN_PAUSE = 1     -- seconds
local MAX_PAUSE = 4
local WALK_SPEED = 1.2  -- walk clip speed that matches their stride at 1.6 m/s

function Villager:start()
  self.home = world.get(self.entity, "Transform3D").position
  self.pause = math.random() * MAX_PAUSE
end

function Villager:update(dt)
  if world.get(self.entity, "NavAgent").moving then
    anim.play(self.entity, "walk", {speed = WALK_SPEED})
    return
  end
  anim.play(self.entity, "idle", {speed = 1})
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
