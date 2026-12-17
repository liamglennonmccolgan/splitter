-- Reaching the flag restarts the level.
local Goal = {}

function Goal:update(dt)
  local player = world.find("player")
  if player and platformer.overlaps(self.entity, player) and not self.reached then
    self.reached = true
    log("Level complete!")
    audio.play("sounds/coin.wav")
    scene.load(scene.current())
  end
end

return Goal
