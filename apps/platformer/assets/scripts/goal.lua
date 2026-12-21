-- Reaching the flag restarts the level.
local Goal = {}

function Goal:onContact(other)
  if world.name(other) == "player" and not self.reached then
    self.reached = true
    log("Level complete!")
    audio.play("sounds/coin.wav", {bus = "pickups"})
    scene.load(scene.current())
  end
end

return Goal
